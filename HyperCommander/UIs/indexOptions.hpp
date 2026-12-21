#pragma once
#include "UniqueLibs/areaFontBinding.hpp"
#include <fmstyle/StylePaint.h>
#include "UniqueLibs/indexStartup.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/system/systemSupport.hpp"
#include "UniqueLibs/systemSessionService.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "HyperIndexer/indexConfig.hpp"
#include "HyperIndexer/indexDataStorage.hpp"
#include "HyperIndexer/service/serviceAccess.hpp"
#include "indexOptionWidgets.hpp"
#include "commonLibs/index/compatibilityNames.hpp"
#include "commonLibs/system/defenderExclusion.hpp"
#include <fmwidgets/DialogCards.h>
#include <QApplication>
#include <QButtonGroup>
#include <QRadioButton>
#include <QProgressBar>
#include "UniqueLibs/qtDialogOutline.hpp"
#include <QProgressDialog>
#include <QStorageInfo>
#include <QTimer>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QComboBox>
#include <QDesktopServices>
#include <QUrl>
#include <QCheckBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QStyle>
#include <QTreeWidget>
#include <cmath>
#include <functional>

namespace hc::index
{
    // QLocale 은 1 KiB 미만만 '바이트'로 옮겨 다른 값의 IEC 기호(KiB · MiB …)와 섞인다. 단위 기호를 B 로 맞춘다.
    inline int DataSizeUnit(qint64 Bytes)
    {
        int Unit = 0;
        for (qint64 Value = qMax<qint64>(0, Bytes); Value >= 1024 && Unit < 5; Value /= 1024) ++Unit;
        return Unit;
    }
    // Unit 을 주면 그 단위로 쓴다. 나란한 막대 값처럼 비교해 읽어야 하는 값은 같은 단위로 맞춘다.
    inline QString DataSizeText(qint64 Bytes, int Unit = -1)
    {
        static constexpr const char* Units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
        Bytes = qMax<qint64>(0, Bytes);
        if (Unit < 0) Unit = DataSizeUnit(Bytes);
        if (!Unit) return QLocale().toString(Bytes) + QStringLiteral(" B");
        return QLocale().toString(Bytes / std::pow(1024.0, Unit), 'f', 2) + ' ' + QLatin1StringView(Units[Unit]);
    }

    inline std::filesystem::path IndexInstallRoot()
    {
        return QDir::toNativeSeparators(QDir::cleanPath(QCoreApplication::applicationDirPath())).toStdWString();
    }

    // 관리자 요청 전에 미리 거른다(최종 판단은 관리자 쪽 systemSessionService가 한다).
    // 서비스 해제는 권한을 줄이므로 언제나 보낸다. 등록은 보호 설치이거나, 권한·소유자 사유만 있고 사용자가 위험
    // 안내를 확인한 경우(acceptWritableInstallRisk)만 보낸다. 그 밖의 요청은 등록 때 동의가 기록된 설치도 받는다.
    inline bool AdminRequestAllowed(const QString& Operation, const QJsonObject& Options)
    {
        if (Operation == "index.serviceMode" && !Options["enable"].toBool()) return true;
        const auto Root = IndexInstallRoot();
        const auto Report = service::ReportInstallation(Root);
        if (!Report.reason_) return true;
        if (!Report.overridable_) return false;
        if (Operation == "index.serviceMode") return Options["acceptWritableInstallRisk"].toBool();
        return service::WritableInstallAccepted(Root);
    }

    inline bool ApplyIndexAdmin(const QString& Operation, const QJsonObject& Options)
    {
        if (!AdminRequestAllowed(Operation, Options)) return false;
        QEventLoop Wait;
        QFutureWatcher<bool> Request;
        QObject::connect(&Request, &QFutureWatcher<bool>::finished, &Wait, &QEventLoop::quit);
        Request.setFuture(QtConcurrent::run([Operation, Options] {
            return hc::sys::AdminSession().Request(Operation, Options, 60000)["outcome"] == "Completed";
        }));
        if (!Request.isFinished()) Wait.exec(QEventLoop::ExcludeUserInputEvents);
        return Request.result();
    }

    enum class ServiceInstallChoice { Protected, Accepted, Cancelled, Refused };

    class IndexOptions final : public QObject
    {
        Q_DECLARE_TR_FUNCTIONS(hc::index::IndexOptions)
    public:
        // 실행 방식에서 서비스 모드를 고를 때 부른다. 일반 사용자가 쓸 수 있는 설치면 SYSTEM 권한 상승 위험을
        // 알리고 확인받는다(기본 단추는 취소). 넘길 수 없는 사유(정션·심볼릭 링크, 해석할 수 없는 권한 등)는 등록할 수 없다고 알린다.
        static ServiceInstallChoice ConfirmServiceMode(QWidget* Parent)
        {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const auto Report = service::ReportInstallation(IndexInstallRoot());
            QApplication::restoreOverrideCursor();
            if (!Report.reason_) return ServiceInstallChoice::Protected;
            const auto Where = QDir::toNativeSeparators(QString::fromStdWString(Report.failed_.wstring()));
            if (!Report.overridable_) {
                hc::ui::MessageDialog::warning(Parent, tr("서비스 모드"),
                    tr("이 설치 폴더는 서비스로 등록할 수 없습니다.\n사유: %1\n경로: %2\n\n"
                       "정션·심볼릭 링크가 없는 일반 폴더로 옮기거나 사용자 모드를 사용하십시오.")
                        .arg(QString::fromLatin1(Report.reason_), Where));
                return ServiceInstallChoice::Refused;
            }
            hc::ui::MessageDialog Box(QMessageBox::Warning, tr("서비스 모드 보안 경고"),
                tr("이 설치 폴더는 일반 사용자 계정으로도 바꿀 수 있습니다. 관리자가 아닌 사용자에게 쓰기 권한이 있거나, "
                   "설치 폴더나 파일의 소유자가 관리자가 아닙니다(소유자는 권한을 고쳐 쓰기 권한을 얻을 수 있습니다).\n경로: %1\n\n"
                   "서비스 모드의 색인기는 SYSTEM 권한으로 실행됩니다. 이 폴더에 쓸 수 있는 프로그램은 hc-indexd.exe나 "
                   "그 DLL을 바꿔 SYSTEM 권한을 얻을 수 있습니다.\n\n"
                   "사용자 모드(로그온할 때 시작)를 쓰거나, 관리자만 쓸 수 있는 폴더(예: Program Files)로 옮긴 뒤 "
                   "서비스 모드를 쓰는 것을 권장합니다.\n\n"
                   "위험을 이해하고 이 폴더에서 서비스로 등록하시겠습니까?").arg(Where),
                QMessageBox::NoButton, Parent);
            auto* Register = Box.addButton(tr("위험을 이해하고 등록"), QMessageBox::AcceptRole);
            auto* Cancel = Box.addButton(tr("취소"), QMessageBox::RejectRole);
            Box.setDefaultButton(Cancel);
            Box.setEscapeButton(Cancel);
            Box.exec();
            return Box.clickedButton() == Register ? ServiceInstallChoice::Accepted : ServiceInstallChoice::Cancelled;
        }

        IndexOptions(QTabWidget* Tabs, std::function<void()> Changed)
            : QObject(Tabs), changed_(std::move(Changed))
        {
            auto* Status = OptionPage(Tabs, tr("상태"), "statusPage");
            auto* Service = OptionCard(Status, tr("색인기"));
            auto* Row = OptionRow();
            dot_ = new fm::ui::Label(QStringLiteral("●"), fm::ui::Label::Meta);
            dot_->setTone(fm::ui::Label::Muted);
            Row->addWidget(dot_);
            status_ = new fm::ui::Label({}, fm::ui::Label::SectionTitle);
            status_->setObjectName(OptionName("status"));
            Row->addWidget(status_, 1);
            run_ = button(Row, "restart", tr("다시 시작"), [this] { control(true); });
            stop_ = button(Row, "stop", tr("중지"), [this] { control(false); });
            Service->addRow(Row);
            details_ = OptionHint(Service, {});
            auto* Startup = choice(Service, "startup", tr("실행 방식"));
            Startup->addItem(tr("기본 (필요할 때 시작 · 유휴 종료)"), int(StartupMode::OnDemand));
            Startup->addItem(tr("로그온할 때 시작 (사용자 모드)"), int(StartupMode::Logon));
            Startup->addItem(tr("서비스 (모든 사용자 · 관리자 설치)"), int(StartupMode::Service));
            auto* Admin = OptionHint(Service, tr("🛡 서비스 모드로 전환하거나 해제할 때 관리자 권한이 필요합니다."));
            connect(Startup, &QComboBox::currentIndexChanged, this, [Startup, Admin] {
                Admin->setVisible(Startup->currentData().toInt() == int(StartupMode::Service) || UserStartupMode() == StartupMode::Service);
            });
            Admin->setVisible(UserStartupMode() == StartupMode::Service);
            auto* Volume = OptionCard(Status, tr("볼륨"));
            volumes_ = new QTableWidget(0, 7);
            volumes_->setObjectName(OptionName("volumes"));
            volumes_->setHorizontalHeaderLabels({tr("볼륨"), tr("파일 시스템"), tr("항목"), tr("수집 방식"), tr("변경 반영"), tr("상태"), {}});
            volumes_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
            volumes_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
            volumes_->horizontalHeader()->setMinimumSectionSize(58);
            volumes_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            volumes_->horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
            volumes_->verticalHeader()->hide();
            Volume->addRow(volumes_);
            auto* Storage = OptionCard(Status, tr("저장 공간"));
            // 막대는 이름 · 내용 색인이 전체 색인 크기에서 차지하는 비율이다(색은 강조색일 뿐 상태가 아니다).
            // 내용 색인이 비어 있으면 이름 색인이 100 % 로 가득 찬다. 크기 글자는 막대와 16 떨어지고 비율을 함께 적는다.
            const auto Meter = [&](const QString& Label, const QString& Key, QLabel*& Value) {
                auto* Line = OptionRow(16);
                auto* Bar = new QProgressBar;
                Bar->setObjectName(OptionName(Key));
                Bar->setRange(0, 100); Bar->setValue(0); Bar->setTextVisible(false); Bar->setFixedHeight(8);
                Bar->setToolTip(tr("전체 색인 크기(이름 색인 + 내용 색인)에서 차지하는 비율"));
                Value = new QLabel(QStringLiteral("—"));
                Value->setObjectName(OptionName(Key + ".value"));
                Value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                Line->addWidget(Bar, 1); Line->addWidget(Value);
                Storage->addRow(Label, Line);
                return Bar;
            };
            nameBar_ = Meter(tr("이름 색인"), "nameBytes", nameSize_);
            contentBar_ = Meter(tr("내용 색인"), "contentBytes", contentSize_);
            dataPath_ = pathRow(Storage, "dataPath", tr("데이터 폴더"), tr("폴더 열기"), false, [this] { moveDataFolder(); });

            auto* Scope = OptionPage(Tabs, tr("색인 범위"), "scope");
            auto* Drives = OptionCard(Scope, tr("색인할 볼륨"));
            // 첫 열(확인 · 드라이브 문자)은 가장 넓은 문자에 맞춘 폭 안에서 가운데 정렬한다.
            driveList_ = new QTreeWidget;
            driveList_->setObjectName(OptionName("drives"));
            driveList_->setColumnCount(2);
            driveList_->setHeaderHidden(true);
            driveList_->setRootIsDecorated(false);
            driveList_->setIndentation(0);
            driveList_->setUniformRowHeights(true);
            driveList_->header()->setStretchLastSection(true);
            driveList_->header()->setSectionResizeMode(0, QHeaderView::Fixed);
            // 머리글(종이색 32) + 드라이브 세 줄이 스크롤 없이 보이는 높이 — 머리글 높이를 따른다
            driveList_->setFixedHeight(driveList_->header()->sizeHint().height() + 82);
            Drives->addRow(driveList_);
            resizeDriveColumn();
            connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged,
                    driveList_, [this] { resizeDriveColumn(); }, Qt::QueuedConnection);
            connect(driveList_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* Item, int Column) {
                if (loading_ || Column) return;
                const auto Guid = Item->data(0, Qt::UserRole).toString();
                included_.removeAll(Guid); excludedVolumes_.removeAll(Guid);
                (Item->checkState(0) == Qt::Checked ? included_ : excludedVolumes_).append(Guid);
                changed_();
            });
            automatic_ = toggle(Drives, "automatic", tr("새 고정 볼륨 자동 색인"));
            removable_ = toggle(Drives, "removable", tr("이동식 볼륨 색인"));
            connect(automatic_, &QCheckBox::toggled, this, [this] { syncDrives(); });
            connect(removable_, &QCheckBox::toggled, this, [this] { syncDrives(); });
            OptionHint(Drives, tr("네트워크 드라이브는 색인 대상에서 제외됩니다."));
            auto* Exclude = OptionCard(Scope, tr("제외"));
            excluded_ = new IndexPathList(Exclude, "exclude", true, changed_);
            hidden_ = toggle(Exclude, "hidden", tr("숨김 · 시스템 파일 포함"));
            folderSize_ = toggle(Exclude, "folderSize", tr("폴더 크기 열에 색인 사용"));

            auto* Search = OptionPage(Tabs, tr("검색"), "search");
            auto* Engines = OptionCard(Search, tr("검색 엔진"));
            auto* Engine = choice(Engines, "engine", tr("빠른 찾기 · 범위 검색"));
            Engine->addItem(tr("자동 (색인기, 없으면 Everything)"), "auto");
            Engine->addItem(tr("HC 색인기"), "hcindex");
            Engine->addItem(tr("Everything"), "everything");
            OptionHint(Engines, tr("예전 ‘검색 범위 · Everything 검색’ 설정은 ‘자동’으로 옮겨집니다."));
            auto* Syntax = OptionCard(Search, tr("질의 문법"));
            auto* Choices = OptionRow(16);
            auto* Group = new QButtonGroup(this);
            const auto Radio = [&](const QString& Key, const QString& Title, const QString& Detail) {
                auto* Card = new fm::ui::Card;
                auto* Layout = new QVBoxLayout(Card);
                auto* Option = new fm::ui::OptionRadio(Title, Detail);
                Option->radio()->setObjectName(OptionName(Key));
                Group->addButton(Option->radio());
                connect(Option->radio(), &QRadioButton::clicked, this, changed_);
                Layout->addWidget(Option); Choices->addWidget(Card, 1);
                return Option->radio();
            };
            basic_ = Radio("syntax.hc", tr("HC 기본"), tr("빠른 찾기의 시작 · 끝 일치와 초성 검색을 사용합니다."));
            compatible_ = Radio("syntax.everything", tr("Everything 호환"), tr("| ! < >, 와일드카드와 wfn: · ww: · parent: · attrib:를 해석합니다."));
            Syntax->addRow(Choices);
            auto* Hangul = OptionCard(Search, tr("한글"));
            korean_ = toggle(Hangul, "korean", tr("한글 초성 검색    ㅂㄱㅅ → 보고서"));
            composing_ = toggle(Hangul, "composing", tr("입력 중 받침을 다음 글자 초성으로도 보기    보곳 → 보고ㅅ"));
            end_ = choice(Hangul, "endMatch", tr("‘끝 일치’ 기준"));
            end_->addItem(tr("확장자를 뺀 이름의 끝"), "stem");
            end_->addItem(tr("확장자를 포함한 전체 이름의 끝"), "full");
            connect(compatible_, &QRadioButton::toggled, this, [this](bool Enabled) { end_->setEnabled(!Enabled); });
            auto* Results = OptionCard(Search, tr("결과"));
            rows_ = number(Results, "rows", tr("한 번에 받을 결과"), 1, 1000, tr(" 행"));
            interval_ = number(Results, "interval", tr("결과 표시 주기"), 50, 5000, tr(" ms"));
            accessible_ = toggle(Results, "accessible", tr("내가 열 수 없는 폴더의 항목 숨기기"));

            auto* Content = OptionPage(Tabs, tr("내용 색인"), "content");
            auto* Enable = OptionCard(Content, tr("내용 색인"));
            bodies_ = toggle(Enable, "content.enabled", tr("파일 내용 색인 사용"));
            OptionHint(Enable, tr("기본은 꺼짐입니다. 색인한 본문에서 두 글자 낱말과 초성으로도 찾습니다."));
            auto* Roots = OptionCard(Content, tr("범위"));
            roots_ = new IndexPathList(Roots, "content.roots", false, changed_);
            roots_->setFixedHeight(184);
            OptionHint(Roots, tr("포함 폴더를 비워 두면 색인 대상 볼륨 전체를 사용합니다. 폴더를 추가하면 해당 폴더와 하위 폴더만 색인합니다."));
            contentExclude_ = new QLineEdit;
            contentExclude_->setObjectName(OptionName("content.exclude"));
            Roots->addRow(tr("추가 제외 폴더"), contentExclude_);
            connect(contentExclude_, &QLineEdit::textEdited, this, [this] {
                roots_->ShowExcludedFolders(ContentExcludedFolders(contentExclusions()));
                changed_();
            });
            auto* Files = OptionCard(Content, tr("대상 파일"));
            text_ = toggle(Files, "content.text", tr("텍스트 · 코드    txt, md, rst, cpp, h, py, json, xml …"), false);
            office_ = toggle(Files, "content.office", tr("Office · PDF · HWP · EPUB · FB2    별도 추출 프로세스에서 읽기"), false);
            maxKb_ = number(Files, "content.maxFileKb", tr("최대 파일 크기"), 1, 16384, tr(" KiB"));
            auto* IndexFiles = OptionCard(Content, tr("색인 파일"));
            contentPath_ = pathRow(IndexFiles, "content.location", tr("색인 파일 위치"), tr("폴더 열기"), false, [this] { moveContentFolder(); });
            stripHtml_ = toggle(IndexFiles, "content.stripHtml", tr("HTML 태그 제거    html, htm, xhtml"));
            OptionHint(IndexFiles, tr("태그 제거를 켜면 색인이 약 10% 작아지고, 태그와 속성 안의 글자는 찾지 않습니다. 바꾸면 내용 색인을 처음부터 다시 만듭니다."));
            connect(stripHtml_, &QCheckBox::clicked, this, [this](bool On) {
                if (hc::ui::MessageDialog::question(parentWidget(), tr("HTML 태그 제거"),
                    tr("이 설정을 바꾸면 적용할 때 내용 색인을 처음부터 다시 만듭니다. 계속하시겠습니까?")) != QMessageBox::Yes)
                    stripHtml_->setChecked(!On);
            });
            auto* Defender = OptionCard(Content, tr("Microsoft Defender 예외"));
            auto* DefenderRow = OptionRow();
            defenderStatus_ = new QLabel;
            defenderStatus_->setWordWrap(true);
            defenderStatus_->setObjectName(OptionName("content.defender.status"));
            DefenderRow->addWidget(defenderStatus_, 1);
            defenderAdd_ = button(DefenderRow, "content.defender.add", tr("예외 등록"), [this] { defender(true); });
            defenderRemove_ = button(DefenderRow, "content.defender.remove", tr("예외 해제"), [this] { defender(false); });
            Defender->addRow(DefenderRow);
            defenderWarning_ = OptionHint(Defender, tr("⚠ 이 설치 폴더는 일반 사용자도 바꿀 수 있습니다. 예외로 등록한 hc-indexd.exe가 바뀌면 그 프로그램이 검사 없이 파일을 읽게 됩니다."));
            defenderWarning_->setVisible(false);
            OptionHint(Defender, tr("Defender는 색인기가 파일을 열 때마다 검사합니다(파일당 수 ms). 예외는 설치된 hc-indexd.exe 한 프로세스에만 적용하며 관리자 권한이 필요합니다."));
            auto* Summary = OptionCard(Content, tr("상태"));
            auto* Actions = OptionRow();
            contentStatus_ = new QLabel;
            contentStatus_->setWordWrap(true);
            Actions->addWidget(contentStatus_, 1);
            refresh_ = button(Actions, "content.refresh", tr("지금 갱신"), [this] { maintenance("content"); });
            rebuild_ = button(Actions, "content.rebuild", tr("다시 만들기"), [this] { maintenance("contentRebuild"); });
            Summary->addRow(Actions);

            auto* Advanced = OptionPage(Tabs, tr("고급"), "advanced");
            auto* Tracking = OptionCard(Advanced, tr("변경 반영"));
            wait_ = toggle(Tracking, "ntfsWait", tr("NTFS 변경이 생기면 바로 읽기 (대기형 저널 읽기)"));
            active_ = number(Tracking, "refsActiveMs", tr("ReFS 읽기 주기 · HC 창이 활성일 때"), 20, 60000, tr(" ms"));
            idle_ = number(Tracking, "refsIdleMs", tr("그 밖"), 20, 300000, tr(" ms"));
            auto* Work = OptionCard(Advanced, tr("색인 작업"));
            priority_ = choice(Work, "priority", tr("최초 색인 우선순위"));
            priority_->addItem(tr("낮음 (백그라운드)"), "low"); priority_->addItem(tr("보통"), "normal");
            threads_ = number(Work, "threads", tr("작업 스레드"), 0, 64);
            threads_->setSpecialValueText(tr("자동"));
            merge_ = number(Work, "merge", tr("델타 병합 기준"), 1, 5000000, tr(" 건"));
            auto* Buffers = OptionCard(Advanced, tr("내용 색인 버퍼"));
            updatePostings_ = number(Buffers, "content.updatePostings", tr("갱신 버퍼 상한"), int(MinContentPostings), int(MaxContentPostings), tr(" 포스팅"));
            buildPostings_ = number(Buffers, "content.buildPostings", tr("최초 구축 버퍼 상한"), int(MinContentPostings), int(MaxContentPostings), tr(" 포스팅"));
            updatePostings_->setSingleStep(100000);
            buildPostings_->setSingleStep(100000);
            OptionHint(Buffers, tr("메모리에 모은 변경이 이 상한에 이르면 색인 파일에 기록합니다. 포스팅 100만 개당 약 17.5 MB입니다(기본: 갱신 200만, 구축 400만)."));
            auto* Settings = OptionCard(Advanced, tr("설정 파일과 로그"));
            pathRow(Settings, "configPath", tr("설정 파일"), tr("위치 열기"), true)->setText(QDir::toNativeSeparators(configPath()));
            OptionHint(Settings, tr("HyperIndexer.json은 hc-indexd.exe와 같은 폴더에 있습니다. 서비스 설정을 적용할 때는 관리자 권한을 확인합니다."));
            logLevel_ = choice(Settings, "log.level", tr("로그 수준"));
            logLevel_->addItem(tr("보통"), "normal"); logLevel_->addItem(tr("오류만"), "error"); logLevel_->addItem(tr("기록 안 함"), "off");
            auto* LogRow = OptionRow();
            logButton_ = button(LogRow, "log.open", tr("로그 열기"), [this] {
                QDesktopServices::openUrl(QUrl::fromLocalFile(QDir(dataPath_->text()).filePath("hc-indexd.log")));
            });
            LogRow->addStretch(); Settings->addRow(LogRow);
            auto* Endpoints = OptionCard(Advanced, tr("Everything 호환 끝점"));
            sdk2_ = toggle(Endpoints, "sdk2", tr("SDK2 창 사용"));
            sdk3_ = toggle(Endpoints, "sdk3", tr("SDK3 파이프 사용"));
            auto* InstanceRow = OptionRow(16);
            instance_ = new QLineEdit;
            instance_->setObjectName(OptionName("instance"));
            instance_->setMaxLength(64);
            owners_ = new QLabel;
            owners_->setWordWrap(true); owners_->setObjectName(OptionName("instanceOwners"));
            InstanceRow->addWidget(instance_, 1); InstanceRow->addWidget(owners_, 1);
            Endpoints->addRow(tr("인스턴스 이름"), InstanceRow);
            OptionHint(Endpoints, tr("인스턴스 이름은 호환 끝점에만 적용됩니다. HC 네이티브 파이프는 서비스에서 HyperCommander.Index, 사용자 모드에서 설치별 고정 이름을 사용합니다."));
            OptionHint(Endpoints, tr("서비스 모드의 SDK2 창은 세션별 evbridge가 제공합니다. 이 창으로 검색하면 호출자의 접근 권한을 확인하지 않습니다. SDK3와 HC 서비스 검색은 호출자 권한으로 거릅니다."));
            connect(instance_, &QLineEdit::textChanged, this, [this] { showOwners(); });
            connect(instance_, &QLineEdit::textEdited, this, changed_);
            for (auto* Form : {Drives, Enable, Roots, Files, IndexFiles, Tracking, Work, Buffers, Settings, Endpoints}) indexCards_ << Form->parentWidget();
            indexCards_ << excluded_ << hidden_;
            for (auto* Layout : {Status, Scope, Search, Content, Advanced}) Layout->addStretch();
            auto* Poll = new QTimer(this);
            connect(Poll, &QTimer::timeout, this, [this, Tabs] {
                if (Tabs->isVisible() && (Tabs->currentIndex() == 0 || Tabs->currentIndex() == 3)) requestStats();
            });
            Poll->start(2500);
        }
        void BindShared(QCheckBox* FolderSize, QCheckBox* Korean, QSpinBox* Interval)
        {
            const auto Bind = [this](QCheckBox* A, QCheckBox* B) {
                connect(A, &QCheckBox::toggled, B, &QCheckBox::setChecked);
                connect(B, &QCheckBox::toggled, A, &QCheckBox::setChecked);
            };
            Bind(folderSize_, FolderSize);
            Bind(korean_, Korean);
            connect(interval_, &QSpinBox::valueChanged, Interval, &QSpinBox::setValue);
            connect(Interval, &QSpinBox::valueChanged, interval_, &QSpinBox::setValue);
        }
        void LoadSearch(const QJsonObject& Search)
        {
            (Search["syntax"] == "everything" ? compatible_ : basic_)->setChecked(true);
            end_->setCurrentIndex(Search["endMatch"] == "full" ? 1 : 0);
            rows_->setValue(Search["pageSize"].toInt(1000));
            composing_->setChecked(Search["composing"].toBool(true));
            accessible_->setChecked(Search["hideInaccessible"].toBool(true));
        }
        void SaveSearch(QJsonObject& Search) const
        {
            Search["syntax"] = compatible_->isChecked() ? "everything" : "hc";
            Search["endMatch"] = end_->currentData().toString();
            Search["pageSize"] = rows_->value();
            Search["composing"] = composing_->isChecked();
            Search["hideInaccessible"] = accessible_->isChecked();
        }
        void Refresh()
        {
            requestStats();
            if (loaded_ && draft() != displayed_) return;
            IndexConfig Disk(configPath());
            if (!Disk.Load()) {
                loaded_ = false;
                details_->setText(tr("설정 파일을 읽을 수 없습니다. %1").arg(QDir::toNativeSeparators(configPath())));
                for (auto* Page : indexCards_) Page->setEnabled(false);
                return;
            }
            load(Disk.Value());
        }
    private:
        void requestStats()
        {
            if (fetching_) return;
            fetching_ = true;
            auto* Watch = new QFutureWatcher<std::optional<QByteArray>>(this);
            connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch] {
                fetching_ = false; showStats(Watch->result()); Watch->deleteLater();
            });
            Watch->setFuture(QtConcurrent::run([] { return IndexClient().Request(Message::Stats, {}, 1500); }));
        }
        void showStats(const std::optional<QByteArray>& Stats)
        {
            const auto State = Stats ? QJsonDocument::fromJson(*Stats).object() : QJsonObject{};
            const bool Service = State["mode"] == "service";
            const auto Volumes = State["volumes"].toArray();
            const QLocale Locale;
            dot_->setTone(Stats ? fm::ui::Label::Ok : fm::ui::Label::Muted);
            status_->setText(Stats ? tr("실행 중 · %1").arg(Service ? tr("서비스 모드") : tr("사용자 모드")) : tr("연결되지 않음"));
            run_->setText(Stats ? tr("다시 시작") : tr("시작"));
            stop_->setEnabled(Stats.has_value());
            qint64 Entries = 0, Bytes = 0;
            bool HasCounts = Stats.has_value() && State.contains("data");
            volumes_->setRowCount(int(Volumes.size()));
            for (int I = 0; I < Volumes.size(); ++I) {
                const auto V = Volumes[I].toObject();
                const auto Root = V["root"].toString(), Track = V["tracking"].toString(), Phase = V["state"].toString();
                const auto Collector = V["collector"].toString();
                Entries += V["entries"].toInteger(); Bytes += V["segmentBytes"].toInteger();
                const auto Label = Phase == "ready" ? tr("● 추적 중") : Phase == "building" ? tr("구축 중") :
                    Phase == "catching-up" ? tr("변경 반영 중") : Phase == "offline" ? tr("분리됨") : Phase == "stale" ? tr("갱신 필요") : tr("오류");
                auto Method = Collector == "mft" ? QStringLiteral("MFT") : Collector.isEmpty() ? QStringLiteral("—") : tr("폴더 열거");
                if (const auto Ms = V["buildMs"].toInteger(); Ms > 0) Method += tr(" · %1초").arg(Locale.toString(Ms / 1000.0, 'f', 1));
                const auto Tracking = V["waitJournal"].toBool() ? tr("대기형 읽기") : Track == "usn" && V["pollMs"].toInt() ?
                    tr("주기 읽기 %1 ms").arg(V["pollMs"].toInt()) : Track == "usn" ? tr("USN 저널") :
                    Track.isEmpty() ? QStringLiteral("—") : tr("디렉터리 알림");
                const QStringList Cells{QDir::toNativeSeparators(Root.left(3)), V["filesystem"].toString(),
                    V.contains("entries") ? Locale.toString(V["entries"].toInteger()) : QStringLiteral("—"),
                    Method, Tracking, Label};
                for (int J = 0; J < Cells.size(); ++J) {
                    if (auto* Cell = volumes_->item(I, J)) Cell->setText(Cells[J]);
                    else {
                        auto* Item = new QTableWidgetItem(Cells[J]);
                        Item->setTextAlignment(Qt::AlignCenter);
                        volumes_->setItem(I, J, Item);
                    }
                }
                volumes_->item(I, 0)->setToolTip(QDir::toNativeSeparators(Root));
                auto* Button = qobject_cast<QPushButton*>(volumes_->cellWidget(I, 6));
                if (!Button || Button->property("root").toString() != Root) {
                    Button = new QPushButton(tr("다시 색인"));
                    Button->setProperty("root", Root);
                    Button->setObjectName(OptionName("rebuild." + Root.left(1)));
                    volumes_->setCellWidget(I, 6, Button);
                    connect(Button, &QPushButton::clicked, this, [this, Root] { maintenance("rebuild", Root); });
                }
                Button->setEnabled(Phase == "ready" || Phase == "catching-up");
            }
            // 머리글 높이는 디자인을 따른다(종이색 32) — 고정 값으로 두면 머리글이 커질 때 마지막 행이 잘린다
            volumes_->setFixedHeight(volumes_->horizontalHeader()->sizeHint().height() + 20 + qMin(5, qMax(1, volumes_->rowCount())) * volumes_->verticalHeader()->defaultSectionSize());
            QStringList Details;
            if (Stats) {
                Details << (Service ? QStringLiteral("HyperCommanderIndex · LocalSystem") : tr("hc-indexd · 현재 사용자"));
                if (State.contains("residentBytes")) Details << tr("상주 메모리 %1").arg(Locale.formattedDataSize(State["residentBytes"].toInteger()));
                if (HasCounts) Details << tr("%1개 항목").arg(Locale.toString(Entries));
            }
            if (loaded_) details_->setText(Details.join(tr(" · ")));
            const auto C = State["content"].toObject();
            const auto ContentBytes = C["bytes"].toInteger();
            nameBar_->setValue(HasCounts && Bytes + ContentBytes ? int(100.0 * Bytes / (Bytes + ContentBytes)) : 0);
            contentBar_->setValue(HasCounts && Bytes + ContentBytes ? 100 - nameBar_->value() : 0);
            // 두 막대의 값은 큰 쪽 단위로 맞추고, 값 칸을 같은 폭으로 둬 막대 길이도 같게 한다.
            const int Unit = qMax(DataSizeUnit(Bytes), DataSizeUnit(ContentBytes));
            const bool Shared = HasCounts && Bytes + ContentBytes > 0;
            nameSize_->setText(!HasCounts ? QStringLiteral("—") : !Shared ? DataSizeText(Bytes, Unit)
                : tr("%1 · %2%").arg(DataSizeText(Bytes, Unit)).arg(nameBar_->value()));
            contentSize_->setText(!HasCounts ? QStringLiteral("—") : !Shared ? DataSizeText(ContentBytes, Unit)
                : tr("%1 · %2%").arg(DataSizeText(ContentBytes, Unit)).arg(contentBar_->value()));
            const int ValueWidth = qMax(nameSize_->sizeHint().width(), contentSize_->sizeHint().width());
            nameSize_->setMinimumWidth(ValueWidth);
            contentSize_->setMinimumWidth(ValueWidth);
            auto Data = State["data"].toString();
            if (Data.isEmpty()) Data = Service || UserStartupMode() == StartupMode::Service ? service::ConfiguredDataDirectory() : UserDataDirectory();
            dataPath_->setText(QDir::toNativeSeparators(Data));
            serviceMode_ = Service;
            logButton_->setEnabled(!dataPath_->text().isEmpty() && QFileInfo(QDir(dataPath_->text()).filePath("hc-indexd.log")).isFile());
            refresh_->setEnabled(C.contains("state") && C["state"] != "disabled");
            rebuild_->setEnabled(refresh_->isEnabled());
            if (Service && !HasCounts) details_->setText(details_->text() + tr(" · 상세 통계는 관리자에게 표시됩니다."));
            QString Phase = C["state"] == "ready" ? tr("준비됨") : C["state"] == "error" ? tr("오류") : C["migrating"].toBool() ? tr("새 형식으로 전환 중") : tr("구축 중");
            if (const auto Progress = C["progress"].toObject(); C["state"] == "building" && Progress["total"].toInteger() > 0)
                Phase += QStringLiteral(" %1%").arg(std::clamp<qint64>(Progress["done"].toInteger() * 100 / Progress["total"].toInteger(), 0, 99));
            contentStatus_->setText(C.contains("documents") ? tr("%1개 문서 · %2 · %3").arg(Locale.toString(C["documents"].toInteger()),
                DataSizeText(ContentBytes), Phase) : C["state"] == "disabled" ? tr("꺼짐") : tr("상태 정보 없음"));
            if (C.contains("failed") || C.contains("truncated"))
                contentStatus_->setText(contentStatus_->text() + tr(" · 실패 %1 · 잘림 %2").arg(Locale.toString(C["failed"].toInteger()), Locale.toString(C["truncated"].toInteger())));
            if (C["foldDeferred"].toBool()) contentStatus_->setText(contentStatus_->text() + tr(" · 디스크 공간이 부족해 병합을 미룸"));
            auto Folder = C["folder"].toString();
            if (Folder.isEmpty()) Folder = base_["content"].toObject()["location"].toString();
            if (Folder.isEmpty()) Folder = Data;
            contentPath_->setText(QDir::toNativeSeparators(Folder));
            serviceDefender_ = Service ? State["defender"].toObject() : QJsonObject{};
            showDefender();
            if (C["updatedMs"].toInteger() > 0) contentStatus_->setText(contentStatus_->text() + tr(" · %1 갱신").arg(Locale.toString(QDateTime::fromMSecsSinceEpoch(C["updatedMs"].toInteger()), QLocale::ShortFormat)));
        }
    public:
        QString Save(bool HcChanged)
        {
            if (!loaded_) return {};
            const auto Draft = draft();
            const bool OnlyHc = HcChanged && Draft == displayed_;
            if (OnlyHc && UserStartupMode() == StartupMode::Service) return {};
            auto Next = settings::UnifiedConfig::Changed(displayed_, Draft, base_);
            auto Compat = Next["compatibility"].toObject();
            if (Compat["instance"].toString().isEmpty()) Compat["instance"] = DefaultCompatibilityInstance;
            Next["compatibility"] = Compat;
            if (Next == base_) return {};
            if (!QRegularExpression(QStringLiteral("\\A[A-Za-z0-9_.-]{1,64}\\z")).match(Compat["instance"].toString()).hasMatch())
                return tr("인스턴스 이름에는 영문, 숫자, 밑줄, 마침표, 하이픈을 사용할 수 있습니다.");
            if (idle_->value() < active_->value()) return tr("ReFS의 유휴 읽기 주기는 활성 읽기 주기 이상이어야 합니다.");
            for (const auto& Item : roots_->Values()) {
                const auto Path = QDir::fromNativeSeparators(Item.toString());
                if (Path.size() < 3 || !Path.front().isLetter() || !Path.mid(1).startsWith(":/"))
                    return tr("내용 색인 범위에는 로컬 드라이브의 절대 경로가 필요합니다. %1").arg(Item.toString());
            }
            QString Problem;
            QJsonObject Saved;
            if (UserStartupMode() == StartupMode::Service) {
                if (!AdminRequestAllowed("index.settings", {})) return tr("이 설치에서 서비스 설정 변경 권한을 확인할 수 없습니다.");
                const auto Reply = adminRequest("index.settings", {{"expected", base_}, {"config", Next}, {"merge", true}});
                if (Reply["outcome"] != "Completed" || !Reply.contains("problem")) return tr("서비스가 변경을 확인하지 못했습니다. 서비스 실행 상태와 관리자 승인 결과를 확인하십시오.");
                Problem = Reply["problem"].toString(); Saved = Reply["config"].toObject();
            } else {
                IndexConfig Disk(configPath());
                Problem = Disk.ApplyEdits(base_, Next);
                // An optional legacy-name migration must never block independent HC preferences.
                if (OnlyHc && !Problem.isEmpty()) return {};
                Saved = Disk.Value();
            }
            if (Problem.startsWith("conflict:")) return tr("다른 창에서 같은 설정(%1)을 변경했습니다. 설정 창을 다시 열어 값을 확인하십시오.").arg(Problem.mid(9));
            if (Problem == "locked") return tr("다른 프로세스가 설정 파일을 저장하고 있습니다. 잠시 후 다시 적용하십시오.");
            if (Problem == "invalid") return tr("색인 범위의 폴더 경로, 목록의 길이 또는 숫자 범위를 확인하십시오.");
            if (Problem == "read") return tr("현재 설정 파일을 읽을 수 없습니다. %1").arg(configPath());
            if (!Problem.isEmpty()) return tr("설정 파일을 쓸 수 없습니다. 설치 폴더의 쓰기 권한과 남은 공간을 확인하십시오.\n%1").arg(configPath());
            load(Saved);
            return {};
        }
    private:
        static QString configPath() { return QDir(QCoreApplication::applicationDirPath()).filePath("HyperIndexer.json"); }
        static QJsonObject adminRequest(QString Kind, QJsonObject Payload, int Timeout = 60000)
        {
            QFutureWatcher<QJsonObject> Watch;
            QEventLoop Loop;
            connect(&Watch, &QFutureWatcherBase::finished, &Loop, &QEventLoop::quit);
            Watch.setFuture(QtConcurrent::run([Kind, Payload, Timeout] { return hc::sys::AdminSession().Request(Kind, Payload, Timeout); }));
            if (!Watch.isFinished()) Loop.exec(QEventLoop::ExcludeUserInputEvents);
            return Watch.result();
        }
        void control(bool Start)
        {
            const auto Mode = UserStartupMode();
            bool Ok;
            if (Mode == StartupMode::Service) {
                hc::system::ServiceConfig Config;
                const auto Expected = L"\"" + (IndexInstallRoot() / L"hc-indexd.exe").wstring() + L"\" service";
                Ok = hc::system::QueryServiceConfiguration(L"HyperCommanderIndex", Config) && !_wcsicmp(Config.binaryPath.c_str(), Expected.c_str())
                    && ApplyIndexAdmin("service.control", {{"name", "HyperCommanderIndex"}, {"control", Start ? "restart" : "stop"}});
            } else {
                IndexClient Client(UserPipeName());
                Ok = !stop_->isEnabled() || Client.Request(Message::Shutdown, {}, 30000).has_value();
                if (Start && Ok) Ok = StartUserIndexer(Mode);
            }
            if (!Ok) hc::ui::MessageDialog::warning(parentWidget(), tr("파일 색인"), tr("색인기 실행 상태를 변경하지 못했습니다. 실행 권한과 설치 경로를 확인하십시오."));
            Refresh();
            QTimer::singleShot(750, this, [this] { Refresh(); });
        }
        QWidget* parentWidget() const { return qobject_cast<QWidget*>(parent()); }
        void moveDataFolder()
        {
            const auto Parent = QFileDialog::getExistingDirectory(parentWidget(), tr("새 색인 데이터 폴더를 만들 위치 선택"),
                QFileInfo(dataPath_->text()).absolutePath());
            if (Parent.isEmpty()) return;
            const auto Mode = UserStartupMode();
            QProgressDialog Progress(tr("색인 데이터를 이동하는 중…"), {}, 0, 0, parentWidget());
            hc::ui::InstallDialogOutline(&Progress);
            Progress.setWindowModality(Qt::WindowModal);
            Progress.setCancelButton(nullptr);
            Progress.setMinimumDuration(0);
            Progress.show();
            DataMoveResult Result;
            if (Mode == StartupMode::Service) {
                const auto Reply = adminRequest("index.moveData", {{"parent", Parent}}, 600000);
                bool Ok = false;
                Result.error_ = Reply["nativeCode"].toString().toUInt(&Ok);
                if (!Ok) Result.error_ = ERROR_NOT_READY;
                Result.path_ = Reply["path"].toString();
                Result.remainingFiles_ = Reply["remainingFiles"].toInt();
                Result.restartError_ = quint32(Reply["restartError"].toInteger());
            } else {
                QFutureWatcher<DataMoveResult> Watch;
                QEventLoop Loop;
                connect(&Watch, &QFutureWatcherBase::finished, &Loop, &QEventLoop::quit);
                Watch.setFuture(QtConcurrent::run([Parent] { return RelocateUserData(Parent); }));
                if (!Watch.isFinished()) Loop.exec(QEventLoop::ExcludeUserInputEvents);
                Result = Watch.result();
                if (Result.restart_ && !StartUserIndexer(Mode)) Result.restartError_ = ERROR_NOT_READY;
            }
            Progress.hide();
            if (Result.error_) {
                QString Detail;
                if (Result.error_ == ERROR_ACCESS_DENIED && Mode == StartupMode::Service)
                    Detail = tr("관리자가 보호하는 로컬 드라이브의 위치를 선택하십시오.");
                hc::ui::MessageDialog::warning(parentWidget(), tr("파일 색인"),
                    tr("데이터 폴더를 이동하지 못했습니다. Windows 오류 %1. %2").arg(Result.error_).arg(Detail).trimmed());
            }
            if (!Result.path_.isEmpty()) dataPath_->setText(QDir::toNativeSeparators(Result.path_));
            if (Result.remainingFiles_ || Result.restartError_) {
                QStringList Notices;
                if (Result.remainingFiles_) Notices.append(tr("이전 데이터 폴더에 %1개 파일이 남았습니다.").arg(Result.remainingFiles_));
                if (Result.restartError_) Notices.append(tr("색인기를 다시 시작하지 못했습니다. Windows 오류 %1.").arg(Result.restartError_));
                hc::ui::MessageDialog::warning(parentWidget(), tr("파일 색인"), Notices.join('\n'));
            }
            Refresh();
            QTimer::singleShot(750, this, [this] { Refresh(); });
        }
        // 본문 색인 파일 위치: 새 폴더를 고른 뒤 옮길지(색인을 잠시 멈추고 복사) 새로 만들지 묻는다. 실제 이동은 색인기가 한다.
        void moveContentFolder()
        {
            const auto Folder = QFileDialog::getExistingDirectory(parentWidget(), tr("내용 색인 파일을 둘 폴더 선택"), contentPath_->text());
            if (Folder.isEmpty()) return;
            const auto Clean = QDir::cleanPath(QDir::fromNativeSeparators(Folder));
            if (Clean.size() < 3 || !Clean.front().isLetter() || Clean.mid(1, 2) != ":/" || GetDriveTypeW(QDir::toNativeSeparators(Clean.left(3)).toStdWString().c_str()) != DRIVE_FIXED) {
                hc::ui::MessageDialog::warning(parentWidget(), tr("색인 파일 위치"), tr("로컬 고정 드라이브의 폴더를 선택하십시오."));
                return;
            }
            hc::ui::MessageDialog Box(QMessageBox::Question, tr("색인 파일 위치"),
                tr("지금 있는 내용 색인 파일을 새 위치로 옮길까요, 새 위치에서 처음부터 다시 만들까요?\n\n"
                   "옮기기: 색인을 잠시 멈추고 파일을 복사한 뒤 원래 파일을 지웁니다.\n다시 만들기: 원래 파일을 지우고 새 위치에서 다시 색인합니다.\n\n새 위치: %1")
                    .arg(QDir::toNativeSeparators(Clean)), QMessageBox::NoButton, parentWidget());
            auto* Move = Box.addButton(tr("옮기기"), QMessageBox::AcceptRole);
            auto* Recreate = Box.addButton(tr("다시 만들기"), QMessageBox::DestructiveRole);
            auto* Cancel = Box.addButton(tr("취소"), QMessageBox::RejectRole);
            Box.setDefaultButton(Move);
            Box.setEscapeButton(Cancel);
            Box.exec();
            if (Box.clickedButton() != Move && Box.clickedButton() != Recreate) return;
            QProgressDialog Progress(tr("내용 색인 파일을 옮기는 중…"), {}, 0, 0, parentWidget());
            hc::ui::InstallDialogOutline(&Progress);
            Progress.setWindowModality(Qt::WindowModal);
            Progress.setCancelButton(nullptr);
            Progress.setMinimumDuration(0);
            Progress.show();
            maintenance(Box.clickedButton() == Move ? "contentMove" : "contentRecreate", Clean);
            Progress.hide();
        }

        static QSettings indexerSettings() { return QSettings(QStringLiteral("HKEY_CURRENT_USER\\Software\\HyperCommander\\Indexer"), QSettings::NativeFormat); }

        // Defender 상태: 가능 여부는 일반 권한으로 읽힌다(MSFT_MpComputerStatus). 등록 여부는 서비스 모드면 서비스가 직접 읽어
        // 상태에 싣고, 기본·로그온 모드는 일반 권한으로 읽을 수 없으므로 마지막 등록 결과와 시각을 보인다.
        void refreshDefender()
        {
            if (defenderFetching_) return;
            defenderFetching_ = true;
            auto* Watch = new QFutureWatcher<std::pair<hc::system::DefenderStatus, bool>>(this);
            connect(Watch, &QFutureWatcherBase::finished, this, [this, Watch] {
                defenderFetching_ = false;
                const auto [Status, Writable] = Watch->result();
                Watch->deleteLater();
                defender_ = Status;
                defenderWritable_ = Writable;
                defenderKnown_ = true;
                showDefender();
            });
            Watch->setFuture(QtConcurrent::run([] {
                // 서비스 모드의 쓰기 가능 설치 경고와 같은 판정(관리자가 보호하지 않는 설치 폴더)
                const auto Report = service::ReportInstallation(IndexInstallRoot());
                return std::pair{hc::system::QueryDefenderStatus(), Report.reason_ != nullptr};
            }));
        }

        void showDefender()
        {
            if (!defenderKnown_) { defenderStatus_->setText(tr("Defender 상태를 확인하는 중…")); defenderAdd_->setEnabled(false); defenderRemove_->setEnabled(false); return; }
            using hc::system::DefenderAvailability;
            const bool Active = defender_.availability == DefenderAvailability::Active;
            defenderAdd_->setEnabled(Active);
            defenderRemove_->setEnabled(Active);
            defenderWarning_->setVisible(Active && defenderWritable_);
            if (!Active) {
                defenderStatus_->setText(defender_.availability == DefenderAvailability::Passive
                    ? tr("Defender 실시간 검사가 꺼져 있거나 다른 백신이 대신하고 있어 예외를 등록할 수 없습니다.")
                    : defender_.availability == DefenderAvailability::Absent ? tr("Microsoft Defender가 없습니다(다른 백신을 쓰는 중이거나 제거됨).")
                    : tr("Defender 상태를 확인할 수 없습니다. 오류 0x%1").arg(defender_.error, 8, 16, QLatin1Char('0')));
                return;
            }
            if (serviceMode_ && serviceDefender_.contains("excluded")) {
                defenderStatus_->setText(serviceDefender_["excluded"].toBool() ? tr("등록됨 · 서비스가 확인함") : tr("등록 안 됨 · 서비스가 확인함"));
                return;
            }
            auto Settings = indexerSettings();
            const auto Result = Settings.value("DefenderExclusion").toString();
            const auto When = QDateTime::fromMSecsSinceEpoch(Settings.value("DefenderExclusionTime").toLongLong());
            const auto Time = QLocale().toString(When, QLocale::ShortFormat);
            defenderStatus_->setText(Result == "added" ? tr("마지막 등록: 성공 · %1").arg(Time) : Result == "removed" ? tr("마지막 해제: 성공 · %1").arg(Time)
                : Result == "failed" ? tr("마지막 요청: 실패 · %1").arg(Time)
                : tr("등록 기록 없음 · 일반 권한으로는 등록 여부를 읽을 수 없습니다."));
        }

        void defender(bool Add)
        {
            // 관리자 도우미가 이 설치의 hc-indexd.exe인지 다시 확인한다(다른 경로는 거부). UAC는 한 번이다.
            const auto Image = QDir::toNativeSeparators(QFileInfo(QDir(QCoreApplication::applicationDirPath()).filePath("hc-indexd.exe")).absoluteFilePath());
            const auto Reply = adminRequest("index.defender", {{"action", Add ? "add" : "remove"}, {"path", Image}});
            const bool Ok = Reply["outcome"] == "Completed";
            auto Settings = indexerSettings();
            Settings.setValue("DefenderExclusion", Ok ? (Add ? "added" : "removed") : "failed");
            Settings.setValue("DefenderExclusionTime", QDateTime::currentMSecsSinceEpoch());
            if (!Ok) hc::ui::MessageDialog::warning(parentWidget(), tr("Microsoft Defender 예외"),
                tr("예외를 바꾸지 못했습니다. 관리자 승인과 Defender 상태를 확인하십시오. 오류 %1").arg(Reply["nativeCode"].toString()));
            if (Ok && Reply.contains("excluded")) serviceDefender_["excluded"] = Reply["excluded"];
            refreshDefender();
            requestStats();
        }

        void maintenance(const QString& Action, const QString& Root = {})
        {
            const bool Relocate = Action == "contentMove" || Action == "contentRecreate";
            auto Payload = Action == "contentRebuild" ? QByteArray("rebuild") : Root.toUtf8();
            if (Relocate) Payload.prepend(Action == "contentMove" ? "move:" : "recreate:");
            bool Applied;
            if (UserStartupMode() == StartupMode::Service) Applied = ApplyIndexAdmin("index.maintenance", {{"action", Action}, {"root", Root}});
            else if (Relocate) {
                // 옮기기는 파일 크기만큼 걸린다. 대기 중에도 창이 다시 그려지도록 작업 스레드에서 기다린다.
                QFutureWatcher<bool> Watch;
                QEventLoop Loop;
                connect(&Watch, &QFutureWatcherBase::finished, &Loop, &QEventLoop::quit);
                Watch.setFuture(QtConcurrent::run([Payload] { return IndexClient().Request(Message::RefreshContent, Payload, 3600000).has_value(); }));
                if (!Watch.isFinished()) Loop.exec(QEventLoop::ExcludeUserInputEvents);
                Applied = Watch.result();
            } else Applied = IndexClient().Request(Action == "rebuild" ? Message::RebuildVolume : Message::RefreshContent, Payload, 5000).has_value();
            if (!Applied) hc::ui::MessageDialog::warning(parentWidget(), tr("파일 색인"), tr("색인 갱신 요청을 받지 못했습니다. 상태를 확인하고 다시 시도하십시오."));
            Refresh();
        }
        void showOwners()
        {
            QStringList Found;
            const auto Add = [&](compat::EndpointOwner Owner, const QString& Type) {
                if (!Owner.present_) return;
                const auto Image = compat::OwnerImage(Owner.pid_);
                const auto Name = QFileInfo(Image).fileName();
                if (SameExecutable(Image, IndexExecutable())) Found << tr("%1 · 이 설치의 색인기").arg(Type);
                else Found << tr("%1 사용 중 · %2").arg(Type, !Name.isEmpty() ? Name : Owner.pid_ ? tr("PID %1").arg(Owner.pid_) : tr("소유 프로세스 확인 불가"));
            };
            const auto Instance = instance_->text().trimmed();
            Add(compat::WindowOwner(Instance), "SDK2"); Add(compat::PipeOwner(Instance), "SDK3");
            owners_->setText(Found.isEmpty() ? tr("사용 가능") : Found.join('\n'));
        }
        QPushButton* button(QHBoxLayout* Row, const QString& Key, const QString& Label, std::function<void()> Clicked)
        {
            auto* Button = new QPushButton(Label);
            Button->setObjectName(OptionName(Key));
            connect(Button, &QPushButton::clicked, this, std::move(Clicked));
            Row->addWidget(Button);
            return Button;
        }
        QLineEdit* pathRow(QFormLayout* Form, const QString& Key, const QString& Label, const QString& Action, bool File,
            std::function<void()> Move = {})
        {
            auto* Row = OptionRow();
            auto* Edit = new QLineEdit; hc::theme::BindCodeFont(Edit);
            Edit->setObjectName(OptionName(Key));
            Edit->setReadOnly(true); Row->addWidget(Edit, 1);
            auto* Open = button(Row, Key + ".open", Action, [Edit, File] {
                if (!Edit->text().isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(File ? QFileInfo(Edit->text()).absolutePath() : Edit->text()));
            });
            Open->setEnabled(!Edit->text().isEmpty());
            connect(Edit, &QLineEdit::textChanged, Open, [Open](const QString& Path) { Open->setEnabled(!Path.isEmpty()); });
            if (Move) button(Row, Key + ".move", tr("폴더 이동…"), std::move(Move));
            Form->addRow(Label, Row);
            return Edit;
        }
        QCheckBox* toggle(QFormLayout* Form, const QString& Key, const QString& Label, bool Switch = true)
        {
            QCheckBox* Box;
            if (Switch) {
                auto* Row = OptionRow(16);
                auto* Caption = new QLabel(Label);
                Caption->setWordWrap(true);
                Box = new fm::ui::Switch;
                Caption->setBuddy(Box);
                Row->addWidget(Caption, 1); Row->addWidget(Box);
                Form->addRow(Row);
            } else {
                // 레이블 | 칸 카드의 체크박스 줄은 칸 열에서 시작한다(시안 12차)
                Box = new fm::ui::WrapCheckBox(Label); fm::ui::addFieldRow(Form, Box);
            }
            Box->setAccessibleName(Label);
            Box->setObjectName(OptionName(Key));
            connect(Box, &QCheckBox::clicked, this, changed_);
            return Box;
        }
        QComboBox* choice(QFormLayout* Form, const QString& Key, const QString& Label)
        {
            auto* Box = new QComboBox;
            Box->setMinimumContentsLength(14);
            Box->setMaximumWidth(330);
            Box->setObjectName(OptionName(Key)); Form->addRow(Label, Box);
            connect(Box, &QComboBox::activated, this, changed_);
            return Box;
        }
        QSpinBox* number(QFormLayout* Form, const QString& Key, const QString& Label, int Min, int Max, const QString& Suffix = {})
        {
            auto* Box = new QSpinBox;
            Box->setGroupSeparatorShown(true); Box->setMaximumWidth(145);
            Box->setRange(Min, Max); Box->setSuffix(Suffix); Box->setObjectName(OptionName(Key));
            Form->addRow(Label, Box);
            connect(Box, &QSpinBox::valueChanged, this, [this] { if (!loading_) changed_(); });
            return Box;
        }
        void syncDrives()
        {
            const QSignalBlocker Block(driveList_);
            for (int I = 0; I < driveList_->topLevelItemCount(); ++I) {
                auto* Item = driveList_->topLevelItem(I);
                const auto Id = Item->data(0, Qt::UserRole).toString();
                const bool Allowed = !Item->data(0, Qt::UserRole + 1).toBool() || removable_->isChecked();
                Item->setFlags(Allowed ? Item->flags() | Qt::ItemIsEnabled : Item->flags() & ~Qt::ItemIsEnabled);
                Item->setCheckState(0, Allowed && !excludedVolumes_.contains(Id) && (automatic_->isChecked() || included_.contains(Id))
                    ? Qt::Checked : Qt::Unchecked);
            }
        }
        // 드라이브 문자 열은 확인 상자와 가장 넓은 문자(W:\)보다 넉넉한 고정 폭으로 두고, 그 안에서 문자를 가운데 정렬한다.
        void resizeDriveColumn()
        {
            const int Indicator = driveList_->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, driveList_);
            driveList_->setColumnWidth(0, Indicator + driveList_->fontMetrics().horizontalAdvance(QStringLiteral("W:\\")) + 40);
        }
        void loadDrives()
        {
            driveList_->clear();
            auto Mask = GetLogicalDrives();
            for (int Drive = 0; Mask; ++Drive, Mask >>= 1) {
                if (!(Mask & 1)) continue;
                wchar_t Root[] = L"A:\\", Id[MAX_PATH]{};
                Root[0] += wchar_t(Drive);
                const auto Type = GetDriveTypeW(Root);
                if ((Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE) || !GetVolumeNameForVolumeMountPointW(Root, Id, MAX_PATH)) continue;
                const auto Guid = QString::fromWCharArray(Id).section('{', 1).section('}', 0, 0);
                if (Guid.isEmpty()) continue;
                const auto Path = QString::fromWCharArray(Root);
                QStorageInfo Info(Path);
                auto* Item = new QTreeWidgetItem(driveList_, {QDir::toNativeSeparators(Path), tr("%1 · %2 · %3").arg(QString::fromLatin1(Info.fileSystemType()),
                    Type == DRIVE_FIXED ? tr("고정") : tr("이동식"), DataSizeText(Info.bytesTotal()))});
                Item->setFlags(Item->flags() | Qt::ItemIsUserCheckable);
                Item->setTextAlignment(0, Qt::AlignCenter);
                Item->setData(0, Qt::UserRole, '{' + Guid + '}');
                Item->setData(0, Qt::UserRole + 1, Type == DRIVE_REMOVABLE);
            }
            syncDrives();
        }
        QStringList contentExclusions() const
        {
            QStringList Parts;
            for (const auto& Part : contentExclude_->text().split(';', Qt::SkipEmptyParts))
                if (!Part.trimmed().isEmpty()) Parts << Part.trimmed();
            return Parts;
        }
        QJsonObject draft() const
        {
            auto Next = base_;
            auto V = Next["volumes"].toObject(), C = Next["content"].toObject(), T = Next["tracking"].toObject();
            V["auto"] = automatic_->isChecked(); V["removable"] = removable_->isChecked();
            V["include"] = QJsonArray::fromStringList(included_); V["exclude"] = QJsonArray::fromStringList(excludedVolumes_);
            Next["volumes"] = V; Next["exclude"] = excluded_->Values(); Next["hiddenAndSystem"] = hidden_->isChecked();
            C["enabled"] = bodies_->isChecked(); C["office"] = office_->isChecked(); C["text"] = text_->isChecked();
            C["roots"] = roots_->Values(); C["maxFileKb"] = maxKb_->value();
            C["stripHtml"] = stripHtml_->isChecked();
            C["updatePostings"] = updatePostings_->value(); C["buildPostings"] = buildPostings_->value();
            C["exclude"] = QJsonArray::fromStringList(contentExclusions());
            Next["content"] = C;
            Next["initialPriority"] = priority_->currentData().toString(); Next["threads"] = threads_->value();
            Next["log"] = QJsonObject{{"level", logLevel_->currentData().toString()}};
            auto Merge = Next["merge"].toObject();
            Merge["deltaEntries"] = merge_->value();
            Next["merge"] = Merge;
            T["refsActiveMs"] = active_->value(); T["refsIdleMs"] = idle_->value(); T["ntfsWait"] = wait_->isChecked();
            Next["tracking"] = T;
            Next["compatibility"] = QJsonObject{{"sdk2", sdk2_->isChecked()}, {"sdk3", sdk3_->isChecked()}, {"instance", instance_->text().trimmed()}};
            return Next;
        }
        void load(const QJsonObject& Config)
        {
            loading_ = true;
            base_ = Config;
            const auto V = Config["volumes"].toObject(), C = Config["content"].toObject(), T = Config["tracking"].toObject();
            automatic_->setChecked(V["auto"].toBool()); removable_->setChecked(V["removable"].toBool());
            included_ = V["include"].toVariant().toStringList(); excludedVolumes_ = V["exclude"].toVariant().toStringList();
            loadDrives();
            hidden_->setChecked(Config["hiddenAndSystem"].toBool()); excluded_->Load(Config["exclude"].toArray());
            bodies_->setChecked(C["enabled"].toBool()); text_->setChecked(C["text"].toBool(true)); office_->setChecked(C["office"].toBool());
            roots_->Load(C["roots"].toArray()); contentExclude_->setText(C["exclude"].toVariant().toStringList().join("; "));
            roots_->ShowExcludedFolders(ContentExcludedFolders(contentExclusions()));
            maxKb_->setValue(C["maxFileKb"].toInt()); wait_->setChecked(T["ntfsWait"].toBool());
            stripHtml_->setChecked(C["stripHtml"].toBool());
            updatePostings_->setValue(C["updatePostings"].toInt()); buildPostings_->setValue(C["buildPostings"].toInt());
            active_->setValue(T["refsActiveMs"].toInt()); idle_->setValue(T["refsIdleMs"].toInt());
            threads_->setValue(Config["threads"].toInt()); merge_->setValue(Config["merge"].toObject()["deltaEntries"].toInt());
            priority_->setCurrentIndex(priority_->findData(Config["initialPriority"].toString()));
            logLevel_->setCurrentIndex(logLevel_->findData(Config["log"].toObject()["level"].toString()));
            const auto Compat = Config["compatibility"].toObject();
            sdk2_->setChecked(Compat["sdk2"].toBool()); sdk3_->setChecked(Compat["sdk3"].toBool());
            auto Instance = Compat["instance"].toString();
            instance_->setText(Instance.isEmpty() ? DefaultCompatibilityInstance : Instance);
            showOwners();
            loaded_ = true; loading_ = false;
            displayed_ = draft();
            for (auto* Page : indexCards_) Page->setEnabled(true);
            refreshDefender();
        }
        std::function<void()> changed_;
        QList<QWidget*> indexCards_;
        QTableWidget* volumes_;
        QTreeWidget* driveList_;
        QStringList included_, excludedVolumes_;
        QCheckBox *automatic_, *removable_, *hidden_, *folderSize_, *korean_, *composing_, *accessible_,
            *bodies_, *text_, *office_, *wait_, *sdk2_, *sdk3_, *stripHtml_;
        QRadioButton *basic_, *compatible_;
        QLineEdit *instance_, *dataPath_, *contentExclude_, *contentPath_;
        QComboBox *end_, *priority_, *logLevel_;
        QSpinBox *rows_, *interval_, *active_, *idle_, *merge_, *threads_, *maxKb_, *updatePostings_, *buildPostings_;
        fm::ui::Label* dot_;
        QLabel *status_, *details_, *owners_, *nameSize_, *contentSize_, *contentStatus_, *defenderStatus_, *defenderWarning_;
        QProgressBar *nameBar_, *contentBar_;
        QPushButton *run_, *stop_, *refresh_, *rebuild_, *logButton_, *defenderAdd_, *defenderRemove_;
        hc::system::DefenderStatus defender_;
        QJsonObject serviceDefender_;
        bool defenderKnown_ = false, defenderFetching_ = false, defenderWritable_ = false, serviceMode_ = false;
        IndexPathList *excluded_, *roots_;
        QJsonObject base_, displayed_;
        bool loaded_ = false, loading_ = false, fetching_ = false;
    };
}
