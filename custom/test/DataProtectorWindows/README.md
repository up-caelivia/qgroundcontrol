# Windows data protection checks

The probe exercises `DataProtector`, `JsonConfigurationStore`, and the legacy
NTRIP settings migration components with synthetic values. It checks encrypted
save and reopen, ignored plaintext JSON, preservation of damaged ciphertext,
and DPAPI rejection of an incorrect context.

The INI check reads synthetic legacy settings, writes and verifies the encrypted
profile, removes the legacy NTRIP group, and reopens the profile. It invokes
these components directly; it does not exercise `NTRIPManager`'s asynchronous
migration, interrupted cleanup, or full application startup.

## Build and run the probe

Use Qt 5.15.2 for MSVC 2019 x64 and a Visual Studio 2019 x64 developer prompt.
From the repository root in that prompt, for example:

```bat
mkdir C:\qgc-persistence-tests\build
mkdir C:\qgc-persistence-tests\fixtures
cd /d C:\qgc-persistence-tests\build
C:\Qt\5.15.2\msvc2019_64\bin\qmake.exe C:\qgroundcontrol-windows-case\custom\test\DataProtectorWindows\DataProtectorWindows.pro CONFIG+=release CONFIG-=debug
C:\jom\jom.exe -j 4
set PATH=C:\Qt\5.15.2\msvc2019_64\bin;%PATH%
release\DataProtectorWindows.exe C:\qgc-persistence-tests\fixtures
release\DataProtectorWindows.exe C:\qgc-persistence-tests\fixtures
```

Adjust the repository, Qt, and jom paths for your environment. The Windows
checkout must contain this test directory. Both invocations must use the same
Windows user and machine or container: DPAPI protects data for that user and
machine. The second run reopens the encrypted store created by the first. The
fixture directory must be dedicated to this probe: the INI check clears its
own synthetic settings and creates or replaces files beneath it.

A successful exit status is zero. Keep the fixture directory when repeating
the test with the same user; use a fresh, empty directory for a fresh test.
These checks do not prove cross-account access behavior or protect against an
attacker acting as the same Windows user.
