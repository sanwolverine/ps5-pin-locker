# PS5 PIN Locker (FW 5.00 – 13.60)

A lightweight PS5 homebrew ELF payload and `websrv` package that lets you **lock and hide games on PS5 (up to firmware 13.60)** behind a salted SHA-256 **PIN**.

## How It Works
1. **PIN Authentication & Session Control:**
   - First visit to `http://<PS5_IP>:9099/` prompts you to create a 4–12 digit Master PIN (stored salted + iterated SHA-256 in `/data/pinlocker/locker.db`).
   - 5 failed PIN attempts trigger a 30-second lockout cooldown.
   - Configurable auto-lock session timeout (default 10 minutes).
2. **Game Hiding & Tab Moving (`app.db` & `appinfo.db`):**
   - Creates a one-time WAL-safe backup (`/system_data/priv/mms/app.db.pinlocker.bak` and `appinfo.db.pinlocker.bak`) before making edits.
   - Toggles visibility across `tbl_contentinfo`, `tbl_conceptmetadata`, all per-user `tbl_iconinfo_*` / `tbl_concepticoninfo_*` / `tbl_info_*` (`nsx_content_flag_*`), and `appinfo.db`, checkpoints SQLite WAL, and reloads `SceShellUI`.
   - **Move between Games & Media:** Shift homebrew or apps between the **Games** and **Media** tabs while preserving native `categoryType` and concept bitmasks (`1162` / `2236`) so titles do not get padlocked.
   - Hidden games and tab moves are written to `app.db`/`appinfo.db` on SSD, so they stay applied across Rest Mode and cold reboots **even before the ELF is re-launched**.
3. **Background Launch Guard:**
   - Scans running processes every 250 ms using `sysctl` + `sceKernelGetAppInfo`.
   - Any process whose `titleId` is marked launch-locked (and not currently unlocked) is immediately terminated (`SIGKILL`) with a native PS5 notification toast.

> **Note on Tethered Exploits (9.20 / 13.20 / 13.60):** Because the jailbreak clears on a full console reboot, **hidden Home Screen tiles & Games/Media tab moves persist automatically across reboots even when the ELF is not running**, while the active **Launch Guard** resumes as soon as `ps5-pin-locker.elf` is launched again (via autoloader, Payload Manager, or `websrv`). For cold-boot protection of the console itself, also enable PS5's built-in **Login Passcode** in *Settings > Users and Accounts > Login Settings*.

## Building in WSL (Ubuntu 24.04)

Run the automated setup & build script from PowerShell:
```powershell
wsl -d Ubuntu-24.04 -u root -- bash /mnt/c/Users/satya/.gemini/antigravity/scratch/ps5-pin-locker/scripts/setup_wsl.sh
```

Or manually inside WSL:
```bash
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make package
```

### Build Outputs
- `ps5-pin-locker.elf` — Standalone ELF payload for `elfldr` (port `9021`), Payload Manager, or autoloaders.
- `dist/websrv/PS5PinLocker/` — `websrv` homebrew package (`eboot.elf`, `homebrew.js`, `sce_sys/icon0.png`).

## Deploying to PS5 13.60

### Option A: Send Standalone `.elf` via `elfldr` (port 9021)
1. Trigger the 13.60 exploit (e.g. Relapse WebKit) so `elfldr` is listening on port `9021` (and load `kstuff-lite` if needed for your games).
2. Send the payload from Windows:
   ```powershell
   python scripts/send_payload.py ps5-pin-locker.elf --host <PS5_IP>
   ```
3. Open `http://<PS5_IP>:9099/` on your phone or PC browser to create your Master PIN and lock/hide games.

### Option B: Install as a `websrv` Package (port 8080)
1. Copy `dist/websrv/PS5PinLocker` to `/data/homebrew/PS5PinLocker` on your PS5 (via FTP or `websrv`), or `/homebrew/PS5PinLocker` on USB.
2. Launch **PS5 PIN Locker** from the `websrv` menu (`http://<PS5_IP>:8080/index.html`).
3. Open `http://<PS5_IP>:9099/` to manage your PIN and locked games.
