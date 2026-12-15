#include "../app/src/windowsUsbConnection.h"
#include <QDir>
#include <QFile>
#include <QProcess>
#include <gtest/gtest.h>

namespace {
using namespace harmony::app::windowsUsb;

TEST(WindowsUsbConnection, DistinguishesHardwareDriverAdapterAndAddressFailures) {
    EXPECT_EQ(parseStatus(R"({"state":"absent"})").state, State::Absent);
    EXPECT_EQ(parseStatus(R"({"state":"driver-missing"})").state, State::DriverMissing);
    EXPECT_EQ(parseStatus(R"({"state":"disabled"})").state, State::Disabled);
    EXPECT_EQ(parseStatus(R"({"state":"no-address"})").state, State::NoAddress);
    EXPECT_EQ(parseStatus(R"({"state":"multiple"})").state, State::Multiple);
    EXPECT_EQ(parseStatus("invalid").state, State::Unknown);
    EXPECT_EQ(parseStatus(R"({"state":"direct"})").state, State::Direct);
    const auto status = parseStatus(R"({"state":"ready","adapter":"Ethernet 2","address":"169.254.1.1","deviceId":"USB-ID"})");
    EXPECT_EQ(status.state, State::Ready);
    EXPECT_TRUE(describe(status).contains("Ethernet 2"));
    EXPECT_TRUE(describe(status).contains("169.254.1.1"));
}

#ifdef Q_OS_WIN
/// Выполняет настоящий сценарий со штатными функциями WMI, подменёнными фикстурой.
QByteArray runScript(const QString& name, const QString& fixture, int& code) {
    QFile file(":/connection/" + name);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QString script = fixture + '\n' + QString::fromUtf8(file.readAll());
    QByteArray utf16;
    for (QChar c : script) { utf16.append(static_cast<char>(c.unicode() & 255)); utf16.append(static_cast<char>(c.unicode() >> 8)); }
    QProcess process;
    process.start(QDir(qEnvironmentVariable("SystemRoot")).filePath("System32/WindowsPowerShell/v1.0/powershell.exe"),
                  {"-NoProfile", "-NonInteractive", "-EncodedCommand", QString::fromLatin1(utf16.toBase64())});
    // PowerShell must see EOF on redirected stdin; CI hosts can also start it slowly.
    process.closeWriteChannel();
    if (!process.waitForFinished(60000)) {
        ADD_FAILURE() << "PowerShell did not finish: " << process.errorString().toStdString()
                      << "; stderr: " << process.readAllStandardError().toStdString();
        process.kill(); process.waitForFinished(1000); code = -1; return {};
    }
    code = process.exitCode();
    return process.readAllStandardOutput();
}

TEST(WindowsUsbConnection, DirectUsbDoesNotNeedNetworkAdapter) {
    const QString fixture = QString::fromLatin1(R"(
function Get-CimInstance {
    param([string]$ClassName)
    if ($ClassName -eq 'Win32_PnPEntity') {
        [pscustomobject]@{PNPDeviceID='USB\VID_046D&PID_C11F\TEST';ConfigManagerErrorCode=0;Service='WinUSB'}
    }
})");
    int code = -1;
    const auto status = parseStatus(runScript("usb-status.ps1", fixture, code));
    EXPECT_EQ(code, 0);
    EXPECT_EQ(status.state, State::Direct);
}

TEST(WindowsUsbConnection, ActualDiagnosticScriptFindsDisabledAndReadyAdapters) {
    // Отключено — только код 22 (устройство отключено в Диспетчере устройств).
    // Легаси-драйвер USBLAN даёт NetEnabled=False и без отключения, когда он не
    // завершил инициализацию: такое состояние — ожидание адреса, а не отключение.
    struct Case { int code; bool enabled; bool hasAddress; State expected; };
    for (const Case& item : {Case{22, false, false, State::Disabled},
                              Case{0, false, false, State::NoAddress},
                              Case{0, true, true, State::Ready}}) {
        const QString fixture = QString::fromLatin1(R"(
function Get-CimInstance {
    param([string]$ClassName, [string]$Filter)
    switch ($ClassName) {
        'Win32_PnPEntity' { [pscustomobject]@{PNPDeviceID='USB\VID_046D&PID_C11F\TEST';ConfigManagerErrorCode=%1} }
        'Win32_NetworkAdapter' { [pscustomobject]@{PNPDeviceID='USB\VID_046D&PID_C11F\TEST';NetEnabled=%2;NetConnectionID='USB test';Index=3} }
        'Win32_NetworkAdapterConfiguration' { [pscustomobject]@{IPAddress=@(%3)} }
    }
})").arg(item.code)
         .arg(item.enabled ? "$true" : "$false")
         .arg(item.hasAddress ? "'169.254.1.1'" : "@()");
        int code = -1;
        const auto status = parseStatus(runScript("usb-status.ps1", fixture, code));
        EXPECT_EQ(code, 0);
        EXPECT_EQ(status.state, item.expected);
    }
}

// Фикстура для восстановления: устройство Harmony и другое устройство, адрес опционален.
QString recoveryFixture(int code, bool present, const QString& address) {
    return QString::fromLatin1(R"ps(
function Get-CimInstance {
    param([string]$ClassName, [string]$Filter)
    if ($ClassName -eq 'Win32_PnPEntity') {
        [pscustomobject]@{PNPDeviceID='USB\SOME_OTHER_DEVICE';ConfigManagerErrorCode=0;Present=$true}
        [pscustomobject]@{PNPDeviceID='USB\VID_046D&PID_C11F\TEST';ConfigManagerErrorCode=%1;Present=%2}
    } elseif ($ClassName -eq 'Win32_NetworkAdapter') {
        [pscustomobject]@{PNPDeviceID='USB\SOME_OTHER_DEVICE';NetConnectionID='Ethernet';Index=1}
        [pscustomobject]@{PNPDeviceID='USB\VID_046D&PID_C11F\TEST';NetConnectionID='Harmony *';Index=3}
    } else {
        if ($Filter -like '*3*') { [pscustomobject]@{IPAddress=@(%3)} }
        else { [pscustomobject]@{IPAddress=@()} }
    }
}
function Disable-PnpDevice { param([string]$InstanceId, [switch]$Confirm); Write-Output "DISABLED:$InstanceId" }
function Enable-PnpDevice { param([string]$InstanceId, [switch]$Confirm); Write-Output "ENABLED:$InstanceId" }
)ps").arg(code).arg(present ? "$true" : "$false").arg(address);
}

TEST(WindowsUsbConnection, RecoveryNeverSendsADisableRequestToTheHarmonyDriver) {
    // Практика: запрос на отключение зависает внутри этого драйвера, когда он уже привязан
    // и ждёт данные. Такое состояние — сказать пользователю переподключить кабель, ничего
    // не посылая драйверу.
    int code = -1;
    const QByteArray output = runScript("usb-recover.ps1", recoveryFixture(0, true, "@()"), code);
    EXPECT_EQ(code, 0);
    EXPECT_TRUE(output.contains("ACTION:reconnect"));
    EXPECT_FALSE(output.contains("DISABLED:"));
    EXPECT_FALSE(output.contains("ENABLED:"));
    EXPECT_FALSE(output.contains("SOME_OTHER_DEVICE"));
}

TEST(WindowsUsbConnection, RecoveryEnablesOnlyTheDisabledHarmonyDevice) {
    int code = -1;
    const QByteArray output = runScript("usb-recover.ps1", recoveryFixture(22, true, "@()"), code);
    EXPECT_EQ(code, 0);
    EXPECT_TRUE(output.contains("ACTION:enable"));
    EXPECT_TRUE(output.contains("ENABLED:USB\\VID_046D&PID_C11F\\TEST"));
    EXPECT_FALSE(output.contains("DISABLED:"));
    EXPECT_FALSE(output.contains("SOME_OTHER_DEVICE"));
}

TEST(WindowsUsbConnection, RecoveryActsOnTheInstanceWhenTheRemoteIsDisconnected) {
    // Можно снять признак отключения и когда пульт сейчас не подключён: привязка
    // произойдёт при следующем подключении кабеля.
    int code = -1;
    const QByteArray output = runScript("usb-recover.ps1", recoveryFixture(22, false, "@()"), code);
    EXPECT_EQ(code, 0);
    EXPECT_TRUE(output.contains("ACTION:enable"));
    EXPECT_TRUE(output.contains("ENABLED:USB\\VID_046D&PID_C11F\\TEST"));
}

TEST(WindowsUsbConnection, RecoveryChangesNothingWhenTheAddressAlreadyExists) {
    int code = -1;
    const QByteArray output = runScript("usb-recover.ps1", recoveryFixture(0, true, "'169.254.1.1'"), code);
    EXPECT_EQ(code, 0);
    EXPECT_TRUE(output.contains("ACTION:none"));
    EXPECT_FALSE(output.contains("DISABLED:"));
    EXPECT_FALSE(output.contains("ENABLED:"));
}
#endif
} // namespace
