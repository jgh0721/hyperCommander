#include "stdafx.h"
#include "osIntegrationSettings.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
#include "HyperCommanderUpdater/updateController.hpp"
/// 고유 라이브러리
#include "UniqueLibs/system/systemSupport.hpp"
/// 공통 라이브러리
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/system/registryValue.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLoggingCategory>
#include <QPushButton>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcOsIntegrationSettings, "hc.settings.osIntegration")

namespace hc::ui {
namespace {
using namespace hc::registry;

constexpr struct LaunchAlias {
    const char* name;
    const char* application;
} Aliases[] = {{"hc", "HyperCommander"}, {"he", "HyperEditor"}, {"ho", "HyperCompare"}};

enum class AliasState { Available, Registered, Conflict, Error };

struct AliasStatus {
    AliasState state;
    quint32 error = ERROR_SUCCESS;
};

RegistryLocation AliasLocation(const QString& Name)
{
    return {Hive::CurrentUser, QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + Name + ".exe"};
}

bool Missing(quint32 Error)
{
    return Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND;
}

AliasStatus ReadAlias(const RegistryLocation& Location, const QString& Program)
{
    WinRegistryBackend Registry;
    const auto Existing = Registry.Enumerate(Location);
    if (Existing) {
        // Own only the plain registration that points to this portable installation.
        // A registration with extra registry data belongs to its original installer.
        if (!Existing.value.info.link && Existing.value.keys.isEmpty() && Existing.value.values.size() == 1) {
            const auto& Default = Existing.value.values.front();
            if (Default.name.isEmpty() && Default.type == REG_SZ) {
                const auto Path = RegistryValueCodec::DecodeText(Default);
                if (Path.lossless && QDir::fromNativeSeparators(Path.text).compare(Program, Qt::CaseInsensitive) == 0)
                    return {AliasState::Registered};
            }
        }
        return {AliasState::Conflict};
    }
    if (!Missing(Existing.error)) return {AliasState::Error, Existing.error};

    // App Paths is shared between registry views. The 32-bit view can reach it
    // through a Windows compatibility link that the registry backend rejects.
    const RegistryLocation Machine{Hive::LocalMachine, Location.key, View::Native64};
    const auto Installed = Registry.QueryInfo(Machine);
    if (Installed) return {AliasState::Conflict};
    if (!Missing(Installed.error)) return {AliasState::Error, Installed.error};
    const auto FileName = Location.key.section('\\', -1).toStdWString();
    if (SearchPathW(nullptr, FileName.c_str(), nullptr, 0, nullptr, nullptr)) return {AliasState::Conflict};
    return {AliasState::Available};
}

quint32 RegisterAlias(const RegistryLocation& Location, const QString& Program)
{
    const auto Text = QDir::toNativeSeparators(Program);
    const auto Encoded = RegistryValueCodec::EncodeText(REG_SZ, Text);
    if (!Encoded) return Encoded.error;

    const auto KeyPath = Location.key.toStdWString();
    DWORD Disposition = 0;
    HKEY Key = nullptr;
    const auto Created = RegCreateKeyExW(HKEY_CURRENT_USER, KeyPath.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &Key, &Disposition);
    if (Created) return Created;
    KeyHandle Cleanup(Key);
    if (Disposition != REG_CREATED_NEW_KEY) return ERROR_ALREADY_EXISTS;

    const auto Error = RegSetValueExW(Key, nullptr, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(Encoded.value.constData()), DWORD(Encoded.value.size()));
    if (Error) {
        WinRegistryBackend Registry;
        const auto Entry = Registry.QueryInfo(Location);
        if (Entry && Entry.value.valueCount == 0 && Entry.value.subkeyCount == 0) Registry.DeleteKey(Location);
    }
    return Error;
}

class OsIntegrationSettings final : public QGroupBox {
    Q_DECLARE_TR_FUNCTIONS(OsIntegrationSettings)
public:
    explicit OsIntegrationSettings(QWidget* Parent) : QGroupBox(tr("OS 통합"), Parent)
    {
        setObjectName("hc.settings.osIntegration");
        auto* Layout = new QGridLayout(this);
        Layout->setContentsMargins(14, 12, 14, 14);
        Layout->setVerticalSpacing(8);
        Layout->setColumnStretch(0, 1);
        auto* Help = new QLabel(tr("Win+R을 누르고 별칭을 입력하면 실행됩니다. 등록과 해제는 현재 Windows 계정에 즉시 적용됩니다."), this);
        Help->setWordWrap(true);
        Layout->addWidget(Help, 0, 0, 1, 3);

        const QDir Root(QCoreApplication::applicationDirPath());
        int Row = 1;
        for (const auto& Alias : Aliases) {
            const auto Name = QString::fromLatin1(Alias.name);
            const auto Application = QString::fromLatin1(Alias.application);
            const auto Location = AliasLocation(Name);
            const auto Program = Root.filePath(Application + ".exe");
            const auto Carrier = Root.filePath(QString::fromLatin1(hc::layout::RootCarrier) + '/' + Application + ".exe");
            auto* Caption = new QLabel(tr("%1 · %2").arg(Name, Application), this);
            auto* Status = new QLabel(this);
            auto* Button = new QPushButton(this);
            Button->setObjectName("hc.settings.launchAlias." + Name);
            Button->setAutoDefault(false);
            Caption->setWordWrap(true);
            Status->setWordWrap(true);
            Layout->addWidget(Caption, Row, 0);
            Layout->addWidget(Status, Row, 1);
            Layout->addWidget(Button, Row++, 2);

            const auto Render = [=](const AliasStatus& Current) {
                const bool Registered = Current.state == AliasState::Registered;
                const bool Installed = QFileInfo(Program).isFile();
                const bool Available = Installed || QFileInfo(Carrier).isFile();
                switch (Current.state) {
                case AliasState::Registered: Status->setText(Installed ? tr("등록됨") : tr("등록됨 · 실행 파일 없음")); break;
                case AliasState::Conflict: Status->setText(tr("다른 앱 또는 설치에서 사용 중")); break;
                case AliasState::Error: Status->setText(hc::sys::Win32ErrorText(Current.error)); break;
                case AliasState::Available: Status->setText(Available ? tr("등록 안 됨") : tr("실행 파일 없음")); break;
                }
                Button->setProperty("registered", Registered);
                Button->setText(Registered ? tr("해제") : tr("등록"));
                Button->setAccessibleName(tr("%1 %2").arg(Caption->text(), Button->text()));
                Button->setToolTip(QDir::toNativeSeparators(Program));
                Button->setEnabled(Registered || (Current.state == AliasState::Available && Available));
            };
            const auto Initial = ReadAlias(Location, Program);
            Render(Initial);
            connect(Button, &QPushButton::clicked, this, [this, Button, Name, Location, Program, Status, Render] {
                const bool Remove = Button->property("registered").toBool();
                const auto Current = ReadAlias(Location, Program);
                auto Error = Current.error;
                if (Remove && Current.state == AliasState::Registered) {
                    Error = WinRegistryBackend().DeleteKey(Location);
                } else if (!Remove && Current.state == AliasState::Available) {
                    if (!QFileInfo(Program).isFile()) hc::update::PrepareRootFiles(Program, this);
                    if (!QFileInfo(Program).isFile())
                        Error = ERROR_FILE_NOT_FOUND;
                    else
                        Error = RegisterAlias(Location, Program);
                }
                Render(ReadAlias(Location, Program));
                if (Error) {
                    qCWarning(lcOsIntegrationSettings) << Name << Error;
                    Status->setText(tr("변경 실패 (%1)").arg(Error));
                    Status->setToolTip(hc::sys::Win32ErrorText(Error));
                } else {
                    Status->setToolTip({});
                }
            });
        }
    }
};
}

QWidget* CreateOsIntegrationSettings(QWidget* Parent)
{
    return new OsIntegrationSettings(Parent);
}
}
