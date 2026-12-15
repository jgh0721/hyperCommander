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
#include "commonLibs/Qt/elidedLabel.hpp"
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
#include <QCheckBox>
#include <fmwidgets/Tag.h>
#include <fmstyle/StyleProps.h>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcOsIntegrationSettings, "hc.settings.osIntegration")

namespace hc::ui {
namespace {
using namespace hc::registry;

constexpr struct LaunchAlias {
    const char* name;
    const char* application;
} Aliases[] = {{"hc", "HyperCommander"}, {"he", "HyperEditor"}, {"ho", "HyperCompare"}};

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

class RegistryAliases final : public AliasBackend {
public:
    AliasStatus Read(const QString& Name, const QString& Program) override
    {
        auto Status = ReadAlias(AliasLocation(Name), Program);
        Status.installed_ = QFileInfo(Program).isFile();
        const auto Carrier = QDir(QCoreApplication::applicationDirPath()).filePath(
            QString::fromLatin1(hc::layout::RootCarrier) + '/' + QFileInfo(Program).fileName());
        Status.available_ = Status.installed_ || QFileInfo(Carrier).isFile();
        return Status;
    }
    quint32 Change(const QString& Name, const QString& Program, bool Register, QWidget* Parent) override
    {
        if (!Register) return WinRegistryBackend().DeleteKey(AliasLocation(Name));
        if (!QFileInfo(Program).isFile()) hc::update::PrepareRootFiles(Program, Parent);
        if (!QFileInfo(Program).isFile()) return ERROR_FILE_NOT_FOUND;
        return RegisterAlias(AliasLocation(Name), Program);
    }
};
}

OsIntegrationSettings::OsIntegrationSettings(QWidget* Parent, AliasBackend* Backend)
    : QGroupBox(tr("OS 통합"), Parent), backend_(Backend)
{
    static RegistryAliases Registry;
    if (!backend_) backend_ = &Registry;
    setObjectName("hc.settings.osIntegration");
    auto* Layout = new QGridLayout(this);
    Layout->setContentsMargins(14, 12, 14, 14);
    Layout->setVerticalSpacing(8);
    Layout->setColumnStretch(2, 1);
    auto* Help = new QLabel(tr("Win+R을 누르고 별칭을 입력하면 실행됩니다."), this);
    Layout->addWidget(Help, 0, 0, 1, 4);
    for (const auto& Alias : Aliases) {
        const auto Name = QString::fromLatin1(Alias.name);
        const auto Application = QString::fromLatin1(Alias.application);
        const auto Program = QDir(QCoreApplication::applicationDirPath()).filePath(Application + ".exe");
        auto* Caption = new QLabel(tr("%1 · %2").arg(Name, Application), this);
        auto* Status = new hc::qt::ElidedLabel(this);
        auto* Pending = new fm::ui::Tag({}, fm::ui::Tag::Warn, this);
        auto* Switch = new QCheckBox(this);
        Switch->setObjectName("hc.settings.launchAlias." + Name);
        Status->setObjectName(Switch->objectName() + ".status");
        Pending->setObjectName(Switch->objectName() + ".pending");
        fm::style::setSwitch(Switch);
        Caption->setBuddy(Switch);
        Switch->setAccessibleName(Caption->text());
        Switch->setToolTip(QDir::toNativeSeparators(Program));
        const int Row = rows_.size() + 1;
        Layout->addWidget(Caption, Row, 0);
        Layout->addWidget(Pending, Row, 1);
        Layout->addWidget(Status, Row, 2);
        Layout->addWidget(Switch, Row, 3);
        rows_.append({Name, Program, Switch, Pending, Status});
        connect(Switch, &QCheckBox::toggled, this, [=, this](bool On) {
            Pending->setText(On ? tr("적용 시 등록") : tr("적용 시 해제"));
            Pending->setVisible(On != rows_[Row - 1].registered_);
            emit Changed();
        });
    }
    Reload();
}

void OsIntegrationSettings::render(Row& Item, const AliasStatus& Status, quint32 Error)
{
    const QSignalBlocker Block(Item.switch_);
    Item.registered_ = Status.state_ == AliasState::Registered;
    Item.switch_->setChecked(Item.registered_);
    Item.switch_->setEnabled(Item.registered_ || (Status.state_ == AliasState::Available && Status.available_));
    Item.pending_->hide();
    Item.status_->setToolTip({});
    if (Error) {
        Item.status_->setText(tr("변경 실패 · %1").arg(hc::sys::Win32ErrorText(Error)));
        Item.status_->setToolTip(Item.status_->text() + "\n" + tr("Windows 오류 코드 %1").arg(Error));
        return;
    }
    switch (Status.state_) {
    case AliasState::Registered: Item.status_->setText(Status.installed_ ? tr("등록됨") : tr("등록됨 · 실행 파일 없음")); break;
    case AliasState::Conflict: Item.status_->setText(tr("다른 앱 또는 설치에서 사용 중")); break;
    case AliasState::Error: Item.status_->setText(hc::sys::Win32ErrorText(Status.error_)); break;
    case AliasState::Available: Item.status_->setText(Status.available_ ? tr("등록 안 됨") : tr("실행 파일 없음")); break;
    }
    Item.status_->setToolTip(Item.status_->text());
}

void OsIntegrationSettings::Reload()
{
    for (auto& Item : rows_) render(Item, backend_->Read(Item.name_, Item.program_));
}

QWidget* OsIntegrationSettings::Apply()
{
    QWidget* Failure = nullptr;
    for (auto& Item : rows_) {
        const bool Register = Item.switch_->isChecked();
        if (Register == Item.registered_) continue;
        // 초안을 편집하는 사이 다른 설치가 차지한 별칭은 해제하거나 덮어쓰지 않는다.
        const auto Current = backend_->Read(Item.name_, Item.program_);
        quint32 Error = Current.error_;
        if (Current.state_ == AliasState::Conflict) Error = ERROR_ALREADY_EXISTS;
        else if (!Error && Register != (Current.state_ == AliasState::Registered))
            Error = backend_->Change(Item.name_, Item.program_, Register, this);
        const auto Actual = backend_->Read(Item.name_, Item.program_);
        if (!Error && Actual.state_ != (Register ? AliasState::Registered : AliasState::Available))
            Error = Actual.error_ ? Actual.error_ : ERROR_WRITE_FAULT;
        render(Item, Actual, Error);
        if (Error) {
            qCWarning(lcOsIntegrationSettings) << Item.name_ << Error;
            if (!Failure) Failure = Item.switch_;
        }
    }
    return Failure;
}
}
