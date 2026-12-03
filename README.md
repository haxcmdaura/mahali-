# محلي — نظام نقاط البيع والمحاسبة والمزامنة

نظام تجزي (مخزن/بقالة) يعمل دون اتصال، بواجهة عربية كاملة (RTL)، يدير
البيع السريع، الجرد، حسابات العملاء والموردين، جلسات الصندوق، المصاريف
والسحوبات، التقارير (الأرباح والزكاة)، الاستردادات، وسجل مراجعة كامل.

- **سطح المكتب**: محطة مركزية للبقالة (نقطة بيع + صندوق + إدارة).
- **أجهزة الطلب**: خطة لاحقة — جهاز يدوي يطلب ويشارك نفس طبقات
  البيانات والخدمات عبر مزامنة HMAC (البنية موجودة في `apps/android/`).

## المزايا

- بيع سريع بلوحة مفاتيح (تعديل الكمية/السعر بعد إضافة المنتج، وفرض سعر حرّ
  مع تسجيله في سجل المراجعة).
- جلسة صندوق يومية تفتح بمبلغ مبدئي وتغلق بالجرد والحساب والفرق.
- مبيعات آجلة للعملاء مع سداد، ومصاريف وسحوبات مع إمكانية عكس القيد.
- تقارير الأرباح/الخسارة والزكاة (2.5% من أساس الزكاة) قابلة للإيقاف.
- استرداد مبيع (يعيد الكميات للجرد ويقيد حركة صندوق عكسية) واسترداد سداد.
- خادم مزامنة مدمج (نقل عبر HTTP + طبقة HMAC) مع نسخة احتياطية WAL.
- سمتان (فاتح/داكن) تُبدَّلان من الإعدادات وتُحفظان، بواجهة بطاقات مسطحة
  وأيقونات مرسومة برمجياً — بدون أصول ثنائية إضافية.

## لقطات الشاشة

<div align="center">
  <img src="docs/screenshots/pos.png" alt="البيع السريع" width="420"/>
  <img src="docs/screenshots/products.png" alt="المنتجات" width="420"/>
  <img src="docs/screenshots/cash-session.png" alt="جلسة الصندوق" width="420"/>
  <img src="docs/screenshots/sales.png" alt="مبيعات اليوم" width="420"/>
  <img src="docs/screenshots/expenses.png" alt="المصاريف والسحوبات" width="420"/>
  <img src="docs/screenshots/reports.png" alt="التقارير" width="420"/>
  <img src="docs/screenshots/refunds.png" alt="الاستردادات" width="420"/>
  <img src="docs/screenshots/settings.png" alt="الإعدادات" width="420"/>
</div>

### النمط الداكن

<div align="center">
  <img src="docs/screenshots-dark/pos.png" alt="البيع السريع — داكن" width="420"/>
  <img src="docs/screenshots-dark/reports.png" alt="التقارير — داكن" width="420"/>
  <img src="docs/screenshots-dark/settings.png" alt="الإعدادات — داكن" width="420"/>
</div>

## المتطلبات

- **Qt 6.4+** (وحدات `Core` و`Sql` و`Network` و`Widgets` و`HttpServer` و`Test`).
- **CMake 3.16+** ومولّد Ninja أو MinGW Makefiles.
- مترجم يدعم **C++17**.

## البناء على Windows

### 1) تثبيت Qt

- حمّل [Qt Online Installer](https://www.qt.io/download-open-source) وفعّل
  توزيعة **Desktop Qt 6.x MinGW 64-bit** (أو MSVC) — أو استخدم
  [aqtinstall](https://github.com/miurahr/aqtinstall) في سطر الأوامر:

  ```powershell
  pip install aqtinstall
  aqt install-qt windows desktop 6.7.2 win64_mingw
  ```

أضف مجلدات الأدوات إلى `PATH` (حسب مكان التثبيت) في كل جلسة أو من الإعدادات:

```powershell
$env:PATH = "C:\Qt\6.7.2\mingw_64\bin;C:\Qt\Tools\mingw1310_64\bin" + $env:PATH
```

### 2) البناء

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

أو بدون Ninja:

```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### 3) التشغيل والتوزيع

```powershell
build\mahali-desktop.exe
```

لتوزيعه على جهاز آخر دون تثبيت Qt، اجمع مكتبات Qt بجانب الـ exe:

```powershell
C:\Qt\6.7.2\mingw_64\bin\windeployqt.exe --release build\mahali-desktop.exe
```

> بدون وسيط، تُنشئ قاعدة البيانات في مجلد بيانات التطبيق تلقائياً
> (`%APPDATA%\mahali`). كما يمكن تمرير مسار قاعدة بيانات صريح:
> `build\mahali-desktop.exe C:\path\to\db.sqlite`.

## البناء على Linux

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/apps/desktop/mahali-desktop            # بيانات في ~/.local/share/mahali
```

## الأيقونة وأدوات المطوّر

- `tools/make_icon.py` يولّد أيقونة التطبيق الافتراضية.
- `tools/seed_demo.py` يملأ قاعدة بيانات تجريبية للعرض (يمكن تمرير `dark`
  كوسيط ثانٍ لضبط السمة الداكنة).
- `apps/screenshot/` (يُبنى مع `-DMAHALI_TOOLS=ON`) يلتقط لقطة لكل صفحة
  بالسمة المخزّنة في الإعدادات.

## الاختبار

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure   # 16 اختبار
```

اختبارات الواجهة (40 سيناريو) تعمل بدون شاشة عبر `offscreen`:

```bash
QT_QPA_PLATFORM=offscreen ./build/tests/tst_ui
```

## بناء نسخة إنتاجية (Production release)

### سطح المكتب — Linux (DEB / TGZ)

يتولّى CPack إنشاء حزمة Debian عادية تعتمد على حزم Qt في التوزيع، مع
`libqt6sql6-sqlite` و`qt6-qpa-plugins` كاعتماديات تشغيل صريحة:

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build-release --parallel "$(nproc)"
cd build-release
cpack -G DEB                 # mahali_1.2.5_amd64.deb
cpack -G TGZ                 # أرشيف محمول بدون مدير حزم
```

ثم:

```bash
sudo apt install ./mahali_1.2.5_amd64.deb
mahali-desktop
```

تثبيت يدوي إلى مسار مخصص:

```bash
cmake --install build-release --prefix /opt/mahali
```

### سطح المكتب — Linux (AppImage محمول)

الـ AppImage يجمع Qt والمكوّنات الإضافية داخل ملف واحد، ولا يحتاج Qt على
الجهاز الهدف. يحتاج `linuxdeploy` و`linuxdeploy-plugin-qt` (روابط التحميل
مذكورة في السكربت):

```bash
./packaging/linux/build-appimage.sh
# إذا كان Qt خارج المسار الافتراضي:
QMAKE="$HOME/Qt/6.7.2/gcc_64/bin/qmake" ./packaging/linux/build-appimage.sh
```

### سطح المكتب — Windows (NSIS EXE)

على Windows مع Qt 6 وNSIS:

```powershell
powershell -ExecutionPolicy Bypass -File packaging\windows\build-installer.ps1 `
    -QtDir C:\Qt\6.7.2\mingw_64
```

أو يدويًا:

```powershell
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_PREFIX_PATH=C:\Qt\6.7.2\mingw_64
cmake --build build-release
cd build-release
cpack -G NSIS -C Release     # mahali-1.2.5-win64.exe
```

قاعدة `install(CODE)` في `apps/desktop/CMakeLists.txt` تشغّل `windeployqt`
على الشجرة المجمّعة، لذلك تتضمّن الحزمة Qt DLLs والمكوّنات الإضافية. لا حاجة
لتشغيلها يدويًا، لكن يمكن التحقق من مسارها عبر
`-DMAHALI_WINDEPLOYQT=C:\Qt\...\bin\windeployqt.exe`.

### الهاتف — Android Release APK

المتطلبات: Qt for Android (arm64)، Android SDK، NDK، JDK 17. المثال أدناه
يفترض Qt 6.5.3 وNDK 25.1.8937393 وplatform 33.

1) إنشاء مفتاح التوقيع مرة واحدة:

```bash
keytool -genkeypair -v \
    -keystore "$HOME/mahali-release.jks" \
    -alias mahali -keyalg RSA -keysize 2048 -validity 10000
```

2) إعداد بيانات التوقيع في متغيّرات البيئة (لا تُرفع إلى Git):

```bash
cp packaging/android/signing.env.example packaging/android/signing.env
# حرّر المسار وكلمات المرور ثم:
source packaging/android/signing.env
```

3) بناء APK بإصدار Release موقّع، مع R8 و`shrinkResources`:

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

الناتج:

```text
build-android-release/apps/android/android-build/mahali-android.apk
```

`CMAKE_BUILD_TYPE=Release` يمرّر `--release` إلى `androiddeployqt`، و
`apps/android/android/build.gradle` يفعّل `minifyEnabled` و
`shrinkResources` مع قواعد `proguard-rules.pro`.

بديل: بناء APK غير موقّع ثم توقيعه بـ`apksigner`:

```bash
# بدون -DQT_ANDROID_SIGN_APK=ON
"$ANDROID_SDK_ROOT/build-tools/33.0.2/apksigner" sign \
    --ks "$HOME/mahali-release.jks" --ks-key-alias mahali \
    --out mahali-release.apk \
    build-android-release/apps/android/android-build/mahali-android.apk
```

### ملاحظات الإصدار

- رقم الإصدار مصدره `project(mahali VERSION ...)` في `CMakeLists.txt`؛
  غيّره قبل كل إصدار.
- حزمة DEB تعتمد على Qt المثبّت في التوزيع، بينما AppImage وNSIS يحملان
  اعتماديات Qt معهما.
- سطح المكتب لا يستخدم QML؛ وحدات QtQuick/Multimedia تُضمّن تلقائيًا في
  APK عبر `androiddeployqt`.
