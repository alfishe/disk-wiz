// shells/qt/main.cpp — DiskWiz native Qt shell: a navigable disk-tree explorer over the
// engine (TDD 06). On Windows, launching elevated makes scans use the fast raw-MFT engine;
// otherwise they use the portable walker.
//
// Automation: --scan <path> scans on startup; --shot <file> saves a PNG of the window once the
// scan is shown and quits. `daily run` is what the scheduler of the system starts: no window.
#include "main_window.hpp"
#include "wtng/daily.hpp"
#include "wtng/state_dir.hpp"

#include <QApplication>

#include <string_view>

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "daily" && std::string_view(argv[2]) == "run") return wtng::run_daily();
    QApplication app(argc, argv);
    app.setApplicationName("DiskWiz");

    QString shotFile;
    std::filesystem::path autoScan;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == "--scan" && i + 1 < args.size()) autoScan = args[++i].toStdU16String();
        else if (args[i] == "--shot" && i + 1 < args.size()) shotFile = args[++i];
    }

    MainWindow window;
    QObject::connect(&window, &MainWindow::scanFinished, &window, [&](bool ok) {
        if (shotFile.isEmpty()) return;
        const auto shoot = [&window, &app, shotFile, ok] {
            window.grab().save(shotFile);
            app.exit(ok ? 0 : 1);
        };
        // The first view needs a moment longer than the scan.
        if (ok) QObject::connect(window.spent(), &SpentView::refreshed, &window, shoot);
        else shoot();
    });
    // A picture for a script looks the same every time.
    if (shotFile.isEmpty()) {
        const std::filesystem::path file = wtng::state_dir() / "window.ini";
        window.remember_in(std::make_unique<QSettings>(QString::fromStdU16String(file.u16string()), QSettings::IniFormat));
    }
    window.show();
    // An auto-scan (incl. the elevated relaunch) goes straight to scanning — no second prompt.
    if (!autoScan.empty()) window.scan(autoScan);
    return app.exec();
}
