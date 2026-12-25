/**
 * DataProvider — single seam between the UI and its data source.
 *
 * Switching data sources
 * ──────────────────────
 *   Mock (default in dev)   VITE_USE_MOCK=true   (or any dev build)
 *   Real Rust IPC           VITE_USE_MOCK=false   (set in .env.production)
 *
 * The interface contract matches the shape of Tauri commands in the Rust core.
 * Any new IPC command should be added here first as a stub returning mock data,
 * then wired to `invoke(...)` in IpcDataProvider once the command exists.
 */

import { invoke } from '@tauri-apps/api/core';
import type { Volume, VolumeKind } from '../types';
import { MOCK_VOLUMES } from './mock';

// ── Interface ─────────────────────────────────────────────────────────────────

export interface DataProvider {
  /**
   * Return the list of mounted / scanned volumes together with their full
   * directory tree.  Backed by `get_system_volumes`.
   */
  listVolumes(): Promise<Volume[]>;

  /**
   * Request data for a specific directory tree (volume or folder).
   * 
   * This is the central seam for retrieving volume structure from the backend, 
   * supporting both full hardware disk scans and instantaneous cache loads.
   *
   * @param path The absolute path to scan (e.g. "/").
   * @param cacheOnly If true, the backend will ONLY attempt to load from a cached `.wtc` 
   *                  file. It will return an error if the cache does not exist, rather 
   *                  than initiating a full disk scan.
   *                  - Use Case: Silent Startup. We want to check if a volume has previous 
   *                    data to load instantly without spinning up a heavy scan.
   * @param useCache If true, the backend checks for an existing cache first and returns it. 
   *                 If false (or if the cache doesn't exist), it executes a full hardware 
   *                 disk scan and overwrites the existing cache upon completion.
   * 
   * Common Use Cases:
   * 1. Explicit Rescan (useCache: false, cacheOnly: false): 
   *    The user explicitly requested a refresh. We MUST hit the disk, bypassing any stale cache.
   * 2. Silent Background Load (useCache: true, cacheOnly: true): 
   *    App startup. Try to instantly load a volume's cache, but do not scan if missing.
   * 3. Standard Open (useCache: true, cacheOnly: false): 
   *    Load from cache if available, but execute a full disk scan if it's the very first time.
   */
  scanVolume(path: string, cacheOnly?: boolean, useCache?: boolean): Promise<Volume>;

  /**
   * Check if macOS Full Disk Access is enabled.
   */
  checkFda(): Promise<boolean>;

  /**
   * Open macOS System Settings for Full Disk Access.
   */
  openFdaSettings(): Promise<void>;
}

// ── Mock implementation ───────────────────────────────────────────────────────

class MockDataProvider implements DataProvider {
  listVolumes(): Promise<Volume[]> {
    // Simulate a short network / IPC round-trip so async usage is exercised.
    return Promise.resolve(MOCK_VOLUMES);
  }

  scanVolume(_path: string, _cacheOnly?: boolean, _useCache?: boolean): Promise<Volume> {
    // Re-return the first mock volume as a stand-in for a scan result.
    return new Promise(resolve =>
      setTimeout(() => {
        const v = { ...MOCK_VOLUMES[0] };
        v.scanTimeSec = 1.84;
        v.scanSpeedText = `${Math.round(v.root.count / 1.84).toLocaleString('en-US')} files/s`;
        resolve(v);
      }, 1200),
    );
  }

  checkFda(): Promise<boolean> {
    return Promise.resolve(true);
  }

  openFdaSettings(): Promise<void> {
    return Promise.resolve();
  }
}

// ── IPC implementation ────────────────────────────────────────────────────────

interface SystemVolume {
  name: string;
  path: string;
  cap_gb: number;
  used_gb: number;
  kind: VolumeKind;
}

interface ScanReport {
  ok: boolean;
  files: number;
  dirs: number;
  bytes_logical: number;
  bytes_allocated: number;
  wall_ms: number;
  backend: string;
  root_id: number;
}

/** Only the saved snapshot was asked for, and there is none. */
export class NoSavedScan extends Error {}

class IpcDataProvider implements DataProvider {
  async listVolumes(): Promise<Volume[]> {
    const sysVols = await invoke<SystemVolume[]>('get_system_volumes');
    return sysVols.map(v => ({
      name: v.name,
      cap: v.cap_gb,
      used: v.used_gb,
      kind: v.kind,
      root: {
        name: v.name,
        path: v.path,
        cat: 'mixed',
        age: 'mixed',
        size: v.used_gb,
        count: 0,
        children: [],
      }
    }));
  }

  // Note: We explicitly pass both camelCase and snake_case properties to ensure
  // successful deserialization across different Tauri IPC macro versions/defaults.
  async scanVolume(path: string, cacheOnly?: boolean, useCache?: boolean): Promise<Volume> {
    const report = await invoke<ScanReport>('scan', { 
      path, 
      cacheOnly, 
      useCache,
      cache_only: cacheOnly,
      use_cache: useCache
    });
    // Every other failure is an exception.
    if (!report.ok) throw new NoSavedScan(path);
    const size_gb = report.bytes_logical / (1024 * 1024 * 1024);
    const scanTimeSec = report.wall_ms / 1000;
    const filesPerSec = scanTimeSec > 0 ? report.files / scanTimeSec : 0;
    const scanSpeedText = `${Math.round(filesPerSec).toLocaleString('en-US')} files/s`;

    return {
      name: path.split('/').pop() || path,
      cap: size_gb,
      used: size_gb,
      kind: 'ssd',
      root: {
        name: path.split('/').pop() || path,
        path: path,
        cat: 'mixed',
        age: 'mixed',
        size: size_gb,
        count: report.files,
        children: [],
      },
      scanTimeSec,
      scanSpeedText,
      scanBackend: report.backend,
      rootId: report.root_id,
    };
  }

  async checkFda(): Promise<boolean> {
    return await invoke<boolean>('check_macos_fda');
  }

  async openFdaSettings(): Promise<void> {
    await invoke<void>('open_macos_fda_settings');
  }
}

// ── Factory ───────────────────────────────────────────────────────────────────

/**
 * `true`  → MockDataProvider  (safe default; works without a running Tauri backend)
 * `false` → IpcDataProvider   (set VITE_USE_MOCK=false in .env.production)
 */
export const USE_MOCK: boolean =
  (import.meta.env.VITE_USE_MOCK ?? 'true') !== 'false';

export const dataProvider: DataProvider = USE_MOCK
  ? new MockDataProvider()
  : new IpcDataProvider();
