# Android data protection checks

The probe exercises `DataProtector` and `JsonConfigurationStore` with synthetic
values in its own Android app. It checks persistence, authentication failures,
missing keys, and that encrypted storage ignores stray plaintext JSON files. Its RSA wrapping
check is an experiment; it is not the production key management approach.

## Build and run the probe

Use the project's Qt 5.15.2 Android kit and an installed Android SDK/NDK. From a
shell with that kit available, for example inside the project's Android build
container, run from the repository root:

```bash
mkdir -p build-docker/dataprotector-probe
cd build-docker/dataprotector-probe
/opt/qt/5.15.2/android/bin/qmake ../../custom/test/DataProtectorAndroid/DataProtectorAndroid.pro -spec android-clang ANDROID_ABIS=arm64-v8a
make -j1 apk
```

Build one ABI at a time: multiple ABI builds can race while staging shared
Android package files. Adjust the Qt path and ABI for the selected kit and
controller. The APK path is printed by `make apk`.

Install the debug APK on the intended device using its serial, then start the
probe and inspect its output:

```bash
adb -s DEVICE_SERIAL install -r PATH_TO_PROBE_APK
adb -s DEVICE_SERIAL shell am start -n org.qgroundcontrol.dataprotectorprobe/org.qtproject.qt5.android.bindings.QtActivity
adb -s DEVICE_SERIAL logcat -d | grep -F 'DataProtector probe:'
```

Run it twice: the second run checks that saved data can be reopened. The
missing-key store tests run only when the probe's store key does not exist;
subsequent runs explicitly report that they were skipped. Logcat may contain
results from older runs, so check timestamps and failure messages. Uninstalling
the probe resets its private test state and key; do not uninstall any other app.

## Full-app migration checks

`run-integration.sh` requires a separately built and installed **debuggable**
full application with package `com.qgroundcontrol.up.ntriptest`. Verify the
APK's actual package name and debuggable flag before installation. It is not
the production package. Install it separately, then run:

```bash
bash custom/test/DataProtectorAndroid/run-integration.sh DEVICE_SERIAL
```

The script starts and stops that test app, replaces its NTRIP encrypted test
file, and writes synthetic legacy JSON and settings into its private storage.
It refuses to proceed if a legacy JSON file or NTRIP settings group already
exists. Use a disposable test app: its current encrypted NTRIP profile will be
removed. It does not access the production app. Successful tests leave a
synthetic encrypted profile in the test app.

The script checks INI migration and plaintext settings cleanup while a different
ntrip.json sits beside the encrypted file. It checks that the JSON fixture stays
unchanged until the script removes it after restarting, that the INI sample
password is absent from the ciphertext, and that ciphertext remains on disk. These checks do not prove that the profile was loaded after
restart, exercise interrupted settings cleanup, or establish that old plaintext
cannot be recovered from storage. The standalone probe checks decryption and
matching plaintext independently.
