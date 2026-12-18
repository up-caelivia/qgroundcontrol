# escape=`
FROM mcr.microsoft.com/dotnet/framework/runtime:4.8-windowsservercore-ltsc2022

SHELL ["powershell", "-NoLogo", "-NoProfile", "-Command", "$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue';"]

# Match the MSVC 2019 x64 kit used by the Windows release workflow.
RUN [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; `
    Invoke-WebRequest https://aka.ms/vs/16/release/vs_buildtools.exe -OutFile C:\vs_buildtools.exe; `
    $installer = Start-Process C:\vs_buildtools.exe -Wait -PassThru -ArgumentList '--quiet', '--wait', '--norestart', '--nocache', '--installPath', 'C:\BuildTools', '--add', 'Microsoft.VisualStudio.Workload.VCTools', '--includeRecommended'; `
    if ($installer.ExitCode -notin @(0, 3010)) { throw "Visual Studio Build Tools failed with exit code $($installer.ExitCode)" }; `
    Remove-Item C:\vs_buildtools.exe

RUN [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; `
    Invoke-Expression ((New-Object Net.WebClient).DownloadString('https://community.chocolatey.org/install.ps1')); `
    choco install python --version=3.11.9 -y --no-progress; `
    if ($LASTEXITCODE -ne 0) { throw 'Python installation failed' }; `
    choco install git -y --no-progress; `
    if ($LASTEXITCODE -ne 0) { throw 'Git installation failed' }

RUN C:\Python311\python.exe -m pip install --no-cache-dir aqtinstall==3.1.19; `
    if ($LASTEXITCODE -ne 0) { throw 'aqtinstall installation failed' }; `
    C:\Python311\python.exe -m aqt install-qt windows desktop 5.15.2 win64_msvc2019_64 -O C:\Qt -m qtcharts; `
    if ($LASTEXITCODE -ne 0) { throw 'Qt installation failed' }

RUN [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12; `
    Invoke-WebRequest https://download.qt.io/official_releases/jom/jom.zip -OutFile C:\jom.zip; `
    Expand-Archive C:\jom.zip -DestinationPath C:\jom; `
    Remove-Item C:\jom.zip; `
    foreach ($package in @('gstreamer-1.0-msvc-x86_64-1.18.1.msi', 'gstreamer-1.0-devel-msvc-x86_64-1.18.1.msi')) { `
        $file = Join-Path 'C:\' $package; `
        Invoke-WebRequest ('https://s3-us-west-2.amazonaws.com/qgroundcontrol/dependencies/' + $package) -OutFile $file; `
        $installer = Start-Process msiexec.exe -Wait -PassThru -ArgumentList '/i', $file, '/qn', '/norestart', 'ADDLOCAL=ALL'; `
        if ($installer.ExitCode -notin @(0, 3010)) { throw "GStreamer installation failed with exit code $($installer.ExitCode)" }; `
        Remove-Item $file `
    }; `
    if (-not (Test-Path C:\gstreamer\1.0\msvc_x86_64)) { throw 'GStreamer x64 installation directory is missing' }

COPY development/docker/windows/build-qgc.cmd C:/tools/build-qgc.cmd
WORKDIR C:/workspaces/qgroundcontrol
ENTRYPOINT ["cmd.exe", "/S", "/C", "C:\\tools\\build-qgc.cmd"]
