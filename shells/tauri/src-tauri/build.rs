// build.rs — link the DiskWiz C ABI (the wtng shared library built by CMake).
//
// If WTNG_LIB_DIR is set, it is used directly (manual override).
// Otherwise, build.rs automatically invokes CMake to configure and build wtng_capi
// from the repo root, making `cargo build` / `tauri dev` / `tauri build` self-sufficient.
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    let manifest_dir = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    // src-tauri -> tauri -> shells -> repo_root
    let repo_root = manifest_dir
        .parent().unwrap()   // shells/tauri
        .parent().unwrap()   // shells
        .parent().unwrap();  // repo root

    let mut lib_dir = if let Ok(dir) = std::env::var("WTNG_LIB_DIR") {
        // Manual override — use the user-specified path.
        PathBuf::from(dir)
    } else {
        // Auto-build: configure + build the C++ core via CMake.
        let build_dir = repo_root.join("build");
        cmake_build(repo_root, &build_dir);
        build_dir.join("capi")
    };

    if lib_dir.join("Release").exists() {
        lib_dir = lib_dir.join("Release");
    } else if lib_dir.join("Debug").exists() {
        lib_dir = lib_dir.join("Debug");
    }

    publish(&lib_dir, &manifest_dir);
    println!("cargo:rustc-link-search=native={}", lib_dir.display());

    // The CMake target is OUTPUT_NAME "wtng" → wtng.dll / libwtng.so / libwtng.dylib.
    println!("cargo:rustc-link-lib=dylib=wtng");

    // On macOS, set rpath so the dylib is found next to the executable at runtime.
    #[cfg(target_os = "macos")]
    {
        println!("cargo:rustc-link-arg=-Wl,-rpath,@executable_path");
        println!("cargo:rustc-link-arg=-Wl,-rpath,@executable_path/../Resources");
        println!("cargo:rustc-link-arg=-Wl,-rpath,{}", lib_dir.display());
    }

    // On Linux, set rpath similarly.
    #[cfg(target_os = "linux")]
    {
        println!("cargo:rustc-link-arg=-Wl,-rpath,$ORIGIN");
        println!("cargo:rustc-link-arg=-Wl,-rpath,$ORIGIN/../lib");
        println!("cargo:rustc-link-arg=-Wl,-rpath,$ORIGIN/../lib/DiskWiz");   // where .deb and .rpm put resources
        println!("cargo:rustc-link-arg=-Wl,-rpath,{}", lib_dir.display());
    }

    println!("cargo:rerun-if-env-changed=WTNG_LIB_DIR");
    // Re-run if the C ABI sources change.
    rerun_if_changed(repo_root);

    tauri_build::build();
}

/// Invoke CMake to configure and build the wtng_capi shared library.
fn cmake_build(repo_root: &Path, build_dir: &Path) {
    // Configure (only if CMakeCache.txt doesn't exist yet).
    if !build_dir.join("CMakeCache.txt").exists() {
        let status = Command::new("cmake")
            .args([
                "-S", &repo_root.to_string_lossy(),
                "-B", &build_dir.to_string_lossy(),
                "-DCMAKE_BUILD_TYPE=Release",
                "-DWTNG_BUILD_TESTS=OFF",
                "-DWTNG_BUILD_BENCH=OFF",
                "-DWTNG_BUILD_CLI=OFF",
            ])
            .status()
            .expect("failed to run cmake — is cmake installed?");
        assert!(status.success(), "cmake configure failed");
    }

    // Build wtng_capi (and its dependency wtng_core).
    let status = Command::new("cmake")
        .args([
            "--build", &build_dir.to_string_lossy(),
            "--target", "wtng_capi",
            "--config", "Release",
        ])
        .status()
        .expect("failed to run cmake --build");
    assert!(status.success(), "cmake build of wtng_capi failed");
}

/// Put the library next to the executable, so that it runs from there, and into libs/, from where
/// tauri.<os>.conf.json bundles it. Always the one that was linked.
fn publish(lib_dir: &Path, manifest_dir: &Path) {
    let name = match std::env::var("CARGO_CFG_TARGET_OS").as_deref() {
        Ok("windows") => "wtng.dll",
        Ok("macos") => "libwtng.dylib",
        _ => "libwtng.so",
    };
    // <target>/<profile>/build/<package>/out
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap());
    let beside = out.ancestors().find(|p| p.file_name().is_some_and(|n| n == "build")).and_then(Path::parent);
    let from = lib_dir.join(name);
    for dir in [Some(manifest_dir.join("libs")), beside.map(Path::to_path_buf)].into_iter().flatten() {
        std::fs::create_dir_all(&dir).unwrap_or_else(|e| panic!("cannot create {}: {e}", dir.display()));
        std::fs::copy(&from, dir.join(name)).unwrap_or_else(|e| panic!("cannot copy {} to {}: {e}", from.display(), dir.display()));
    }
    println!("cargo:rerun-if-changed={}", from.display());
}

/// Tell Cargo to re-run this build script when C/C++ sources change.
fn rerun_if_changed(repo_root: &Path) {
    // Watch the CAPI and core source directories.
    for dir in ["capi/src", "capi/include", "core/src", "core/include"] {
        let path = repo_root.join(dir);
        if path.exists() {
            println!("cargo:rerun-if-changed={}", path.display());
        }
    }
    // Also watch the root CMakeLists.txt.
    println!("cargo:rerun-if-changed={}", repo_root.join("CMakeLists.txt").display());
}
