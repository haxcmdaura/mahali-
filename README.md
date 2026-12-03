<div align="center">

<img src="logo.jpg" alt="Mahali logo" width="132" />

# Mahali POS & ERP

**A comprehensive, offline-first, multi-platform Point of Sale and ERP system built with Qt 6, C++ and QML.**

[![Version](https://img.shields.io/badge/version-1.2.5-2563eb?style=flat-square)](https://github.com/haxcmdaura/mahali-/releases)
[![Qt](https://img.shields.io/badge/Qt-6.5.3-41cd52?style=flat-square&logo=qt&logoColor=white)](https://www.qt.io/)
[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![SQLite](https://img.shields.io/badge/SQLite-3-003B57?style=flat-square&logo=sqlite&logoColor=white)](https://sqlite.org/)
[![Platforms](https://img.shields.io/badge/platforms-Linux%20%7C%20Windows%20%7C%20Android-7c3aed?style=flat-square)]()
[![Sync](https://img.shields.io/badge/sync-HMAC--SHA256-0f766e?style=flat-square)]()
[![License](https://img.shields.io/badge/license-Proprietary-b91c1c?style=flat-square)](LICENSE)

**Arabic · Français · English** — full RTL support, light & dark themes, and an interface designed for busy shop counters.

</div>

---

## 📖 Overview

Mahali is a complete retail management system for small and medium grocery shops. It combines a fast desktop till with a modern Android companion app that keeps selling when the network is down.

The desktop application is the shop's central hub: point of sale, inventory, customers, suppliers, purchases, cash sessions, expenses, refunds, reports and a built-in sync server. The Android application works as a connected handheld till or as a fully standalone phone — no PC required.

All device data lives in SQLite. Sales, debts, payments, purchases and product changes are written locally first, then delivered to the PC through a durable sync outbox with exactly-once semantics.

---

## ✨ Key Features

### 🖥️ Desktop — central shop workstation

| Area | Capabilities |
|---|---|
| **Point of sale** | Keyboard-first checkout, barcode/name search, weight sales, carton/piece sales, price overrides with audit trail |
| **Inventory** | Products, stock movements, quick items, restock reminders, multi-level packaging: **pallet / carton / piece** |
| **Supplier invoices** | Camera capture on Android, OCR-assisted entry on the PC, review and approval workflow |
| **Purchases & suppliers** | Purchase invoices, supplier payments, supplier returns, average-cost accounting |
| **Customers** | Debts, repayments, cancellations, full merged ledger with running balance, settle payment from the ledger |
| **Cash management** | Daily cash sessions, opening float, cash movements, closing count and variance |
| **Accounting** | Expenses, owner drawings, refunds, profit/COGS, zakat (2.5% of the zakat base), audit log |
| **Occasions** | Seasonal events and offers with dedicated themes and price overrides |
| **Reports** | Daily takings, sales, profit, stock, customer/supplier balances, zakat and exportable reports |
| **Backup** | Automatic daily backups, restore workflow, WAL-safe copies |
| **Sync server** | HMAC-authenticated HTTP API on a dedicated worker thread with per-thread SQLite connection |

### 📱 Android — modern handheld POS

| Area | Capabilities |
|---|---|
| **UI** | Material Design 3 theme, custom line icons, rounded cards, bottom navigation, light/dark mode |
| **First run** | **Standalone** (no PC) or **Connected** (pair with the shop PC) |
| **Sales** | Offline-first sales, weight products, cart, floating cart sheet, cash and credit checkout |
| **Customers** | Customer list/editor, debts, phone book style search |
| **Invoices** | This phone's sales plus the shop-wide sales feed from the PC |
| **Scanner** | ZXing barcode/QR scanner with live camera preview, torch, autofocus and multi-format decoding |
| **Printing** | Bluetooth ESC/POS thermal receipt printing |
| **Wholesale** | **Achats** tab: scan a piece, carton or pallet barcode, choose quantity and total cost, receive stock |
| **Supplier invoices** | Camera capture and upload of supplier invoices to the PC |
| **Occasions** | View and manage events and offers from the phone |
| **Sync** | Durable outbox, negative-ID remapping, automatic retry and conflict-safe stock handling |

---

## 🏗️ Architecture & Tech Stack

```mermaid
flowchart LR
    subgraph Phone["Android phone"]
        A["QML · Material 3"] --> B["AndroidBackend"]
        B --> C[("SQLite device DB")]
        B --> D["Sync outbox"]
        B --> E["Bluetooth ESC/POS"]
        B --> F["ZXing camera scanner"]
    end

    subgraph PC["Desktop PC"]
        G["Qt Widgets UI"] --> H["ServerController"]
        H --> I["SyncServer · worker thread"]
        I --> J[("SQLite server DB · WAL")]
        G --> J
    end

    D -->|"HMAC-signed HTTP"| I
    I -->|"signed responses"| D
```

| Layer | Technology |
|---|---|
| Language | **C++17** |
| UI | **Qt Widgets** (desktop), **QML / Material 3** (Android) |
| Framework | **Qt 6.5.3** |
| Database | **SQLite 3** — WAL on the server, rollback journal on devices |
| Build | **CMake 3.16+** + **CPack** |
| Android decoding | **zxing-cpp v2.2.0** via CMake `FetchContent` |
| Android printing | Qt Bluetooth SPP + ESC/POS |
| Packaging | DEB, TGZ, NSIS, AppImage script, signed Release APK |

### Repository layout

```text
core/        Domain models and shared business rules
data/        SQLite schema, migrations, repositories, services, backups
network/     Sync protocol, outbox coordinator, client, threaded server
ui/          Desktop Qt Widgets pages, dialogs and theme
apps/        desktop/, android/ and developer tools
packaging/   Linux, Windows and Android packaging assets
translations/ Arabic, French and English catalogues
tests/       Unit, integration and UI tests
docs/        Protocol, financial model and design documents
```

---

## 🔐 Security & Data Integrity

- **HMAC-SHA256 authentication** for every write request.
- **HMAC-signed responses** so the phone never trusts an unsigned or tampered reply.
- **Timestamped signed GETs** with a short acceptance window; the sync key never travels on the wire.
- **Constant-time MAC comparison** on the PC.
- **Exactly-once sync journal** keyed by `(device_id, op_id)`.
- **Negative-ID remapping**: products, customers, occasions, purchases and queued operations are rewritten atomically when the PC assigns real ids.
- **Per-thread SQLite connections**; the HTTP server runs on a dedicated worker thread.
- **Request body limits** (5 MB JSON / 15 MB invoice images) and **per-IP rate limiting**.
- **Transactional money paths**: sale, stock movement, cash movement, audit entry and outbox row commit together.
- **No proprietary cloud dependency** — all data stays on the shop's machines.

> ⚠️ Transport is currently plain HTTP for the local shop network. Deploy on a trusted LAN or VPN; TLS with certificate pinning is the next hardening step.

---

## 🚀 Installation & Build

### Prerequisites

- **Qt 6.5.3** (recommended) with `Core`, `Sql`, `Network`, `Widgets`, `HttpServer`, `Test` and `PrintSupport`
- **CMake 3.16+**
- **C++17 compiler** (GCC, Clang or MSVC)
- Linux: `lrelease` from Qt Linguist tools
- Android: Qt for Android (arm64), Android SDK, NDK, JDK 17

Optional Qt installation via `aqtinstall`:

```bash
pip install aqtinstall
aqt install-qt linux desktop 6.5.3 linux_gcc_64
```

---

### 🐧 Desktop — Linux

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel "$(nproc)"
./build/apps/desktop/mahali-desktop
```

Data is stored under:

```text
~/.local/share/mahali/
```

A specific database can be supplied:

```bash
./build/apps/desktop/mahali-desktop /path/to/mahali.sqlite
```

### 📦 Linux packages

```bash
cmake -S . -B build-release \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-release --parallel "$(nproc)"
cd build-release

cpack -G DEB    # mahali_1.2.5_amd64.deb
cpack -G TGZ    # mahali-1.2.5-Linux.tar.gz
```

Install the DEB:

```bash
sudo apt install ./mahali_1.2.5_amd64.deb
mahali-desktop
```

The DEB declares `libqt6sql6-sqlite` and `qt6-qpa-plugins` as runtime dependencies. The TGZ is a portable archive for systems that already have Qt available.

### 🖼️ AppImage

`linuxdeploy` and `linuxdeploy-plugin-qt` are required:

```bash
./packaging/linux/build-appimage.sh
```

Set `QMAKE` if Qt is outside the default path:

```bash
QMAKE="$HOME/Qt/6.5.3/gcc_64/bin/qmake" ./packaging/linux/build-appimage.sh
```

The AppImage bundles Qt, so it runs without a Qt installation on the target machine.

---

### 🪟 Desktop — Windows

Requirements: Qt 6 for Windows + CMake + NSIS. The helper script configures, builds and produces the installer:

```powershell
powershell -ExecutionPolicy Bypass -File packaging\windows\build-installer.ps1 `
    -QtDir C:\Qt\6.5.3\mingw_64
```

Manual build:

```powershell
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_PREFIX_PATH=C:\Qt\6.5.3\mingw_64
cmake --build build-release
cd build-release
cpack -G NSIS -C Release
```

The installer runs `windeployqt` during staging, so the Qt runtime and plugins are included. Override the tool path if needed:

```powershell
cmake ... -DMAHALI_WINDEPLOYQT=C:\Qt\6.5.3\mingw_64\bin\windeployqt.exe
```

Data is stored under:

```text
%APPDATA%\mahali\
```

---

### 🤖 Android — signed Release APK

The Android target compiles the same `core`, `data` and `network` libraries as the desktop app, plus Qt Quick, Multimedia, Bluetooth and zxing-cpp.

1. Create a release keystore once:

```bash
keytool -genkeypair -v \
  -keystore "$HOME/mahali-release.jks" \
  -alias mahali \
  -keyalg RSA -keysize 2048 -validity 10000
```

2. Configure signing variables:

```bash
cp packaging/android/signing.env.example packaging/android/signing.env
# edit path and passwords
source packaging/android/signing.env
```

3. Build:

```bash
export QT_HOST_PATH="$HOME/Qt/6.5.3/gcc_64"
export ANDROID_SDK_ROOT="$HOME/Android/Sdk"
export ANDROID_NDK_ROOT="$HOME/Android/Sdk/ndk/25.1.8937393"

"$HOME/Qt/6.5.3/android_arm64_v8a/bin/qt-cmake" \
  -S . -B build-android-release \
  -DCMAKE_BUILD_TYPE=Release \
  -DQT_ANDROID_SIGN_APK=ON \
  -DANDROID_SDK_ROOT="$ANDROID_SDK_ROOT" \
  -DANDROID_NDK_ROOT="$ANDROID_NDK_ROOT" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-33

cmake --build build-android-release --target apk --parallel
```

Output:

```text
build-android-release/apps/android/android-build/mahali-android.apk
```

Release hardening:

- `minifyEnabled true`
- `shrinkResources true`
- ProGuard/R8 keep rules for the Qt JNI bridge
- signed with the production keystore
- ARM64 native libraries

Install on a connected phone:

```bash
adb install -r build-android-release/apps/android/android-build/mahali-android.apk
```

---

### 🧪 Tests

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel "$(nproc)"
ctest --test-dir build --output-on-failure -j"$(nproc)"
```

The suite covers the data layer, transactions, stock, sales, customers, sync protocol, server, coordinator, scheduler, desktop UI and Android backend. UI tests run headless with:

```bash
QT_QPA_PLATFORM=offscreen ./build/tests/tst_ui
```

---

## 👤 User Guide

### First launch — Desktop

1. Choose the interface language.
2. Create the administrator name and recovery word.
3. Open a cash session before recording cash sales.
4. Use **Settings** to review the sync address, port and shared sync key.

### First launch — Android

On first run the phone asks how it will be used:

| Mode | What it does |
|---|---|
| **J'ai un PC (Synchronisation)** | Opens Settings so the phone can be paired with the shop PC. |
| **Téléphone uniquement (Standalone)** | Hides sync controls and runs entirely from the phone database. |

To pair with a PC:

1. Put the phone and PC on the same Wi-Fi/LAN.
2. On the PC, open **Settings** and note the LAN address, port (`8080` by default) and sync key.
3. On the phone, open **Réglages**, enter `http://<PC-IP>:8080` and the same key.
4. Use **Tester la connexion**, then **Synchroniser maintenant**.

### Barcode / QR scanner

- Tap the camera button in **Vente**, **Produits**, **Achats** or the product editor.
- Keep the code inside the green frame.
- The torch is enabled automatically for low light; the lightning button toggles it.
- Scanning works with barcodes and QR codes (piece, carton or pallet barcode).
- In POS, a scan adds the matching product to the cart. Unknown codes are placed in search.

### Wholesale purchases — Achats

1. Open **Plus → Achats**.
2. Tap **Scanner un code-barres**.
3. Scan a piece, carton or pallet barcode.
4. Confirm the quantity and total cost.
5. Tap **Enregistrer l'achat**.

Mahali records the purchase locally, increases stock, stores the purchase line and queues a **Purchase** operation for the PC. The purchase appears in the recent list even while offline.

### Synchronization model

- Every sale, debt, payment, product edit and purchase is committed to the local SQLite database with an outbox row in the same transaction.
- The outbox drains to the PC over HMAC-signed HTTP whenever the network is available.
- The PC records each operation in an applied-ops journal, so retries are idempotent.
- A lost response never loses a sale: the operation stays pending and is retried.
- Negative phone-created ids are remapped to PC ids before dependent operations are sent.

### Data, backups and multi-device safety

- Desktop: daily automatic backups next to the database.
- Android: durable local database; the outbox survives app restarts.
- Product stock changes are recorded as stock movements. Sale and purchase operations carry their piece counts so the PC and phone reconcile the same shelf count.
- The Android app can be used as a standalone till without ever connecting to a PC.

---

## 🖼️ Screenshots

<details open>
<summary><strong>Desktop</strong></summary>

<div align="center">

<img src="docs/screenshots/pos.png" alt="Desktop POS" width="48%" />
<img src="docs/screenshots/products.png" alt="Inventory" width="48%" />
<img src="docs/screenshots/reports.png" alt="Reports" width="48%" />
<img src="docs/screenshots/settings.png" alt="Settings" width="48%" />

</div>
</details>

<details>
<summary><strong>Dark theme</strong></summary>

<div align="center">

<img src="docs/screenshots-dark/pos.png" alt="Dark POS" width="48%" />
<img src="docs/screenshots-dark/reports.png" alt="Dark reports" width="48%" />
<img src="docs/screenshots-dark/settings.png" alt="Dark settings" width="48%" />

</div>
</details>

---

## 📚 Documentation

| Document | Contents |
|---|---|
| [`docs/SYNC_PROTOCOL.md`](docs/SYNC_PROTOCOL.md) | HMAC auth, signed reads, endpoints, idempotency and error taxonomy |
| [`docs/FINANCIAL_MODEL.md`](docs/FINANCIAL_MODEL.md) | Money, COGS, average cost, cash and zakat rules |
| [`docs/supplier_invoice_ocr_design.md`](docs/supplier_invoice_ocr_design.md) | Supplier invoice capture, upload and OCR workflow |
| [`docs/occasions_android_design.md`](docs/occasions_android_design.md) | Occasions, offers and phone-side theming |
| [`docs/verify-report.md`](docs/verify-report.md) | Verification and test evidence |

---

## 📦 Release Status

- **Version:** `1.2.5`
- **Desktop:** Linux DEB / TGZ, Windows NSIS
- **Android:** signed arm64 Release APK
- **Database schema:** migration-managed and backward compatible
- **Tests:** full suite green (`20/20` CTest targets)
- **UI:** Material 3 phone interface, desktop light/dark themes, Arabic RTL / French / English
- **License:** Proprietary — see [`LICENSE`](LICENSE)

### Licensing & Distribution

Mahali uses a **proprietary licensing model**. The Software is not open source.
All rights are reserved by the Licensor.

#### Android APK — free for testing and retail use

- The Android APK is provided **free of charge** for testing and commercial
  retail use.
- You may install and use the APK on your own Android devices.
- You may **not** reverse engineer, decompile, disassemble, modify, or create
  derivative works of the APK or its source code.
- You may **not** redistribute, publish, sublicense, sell, rent, or otherwise
  make the APK or its source code available as a product or competing service
  without prior written permission.

#### Desktop Application — commercial license required

- The Desktop Application is a **premium, commercial product**.
- A valid paid license is required to use it legally.
- Redistribution, reverse engineering, modification, sublicensing, or creating
  derivative works from the Desktop Application, its binaries, or its source
  code is strictly prohibited.
- Desktop source code and binaries are closed-source and confidential.

#### Third-party components

The Software includes third-party components such as **Qt** and **zxing-cpp**,
which remain subject to their own licenses and copyright notices. Nothing in the
Mahali EULA overrides those terms.

For licensing, commercial, or distribution inquiries, contact the Licensor
through the official Mahali distribution or support channel.

---

<div align="center">

**Mahali** — built for real shops: fast at the counter, resilient when the network is not.

</div>
