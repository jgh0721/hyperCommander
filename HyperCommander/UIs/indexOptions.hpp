#pragma once
#include "UniqueLibs/indexStartup.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/system/systemSupport.hpp"
#include "UniqueLibs/systemSessionService.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "HyperIndexer/indexConfig.hpp"
#include <QApplication>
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
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <functional>

namespace hc::index
{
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

        IndexOptions(QTabWidget* Tabs, QFormLayout* Status, std::function<void()> Changed)
            : QObject(Tabs), changed_(std::move(Changed))
        {
            volumes_ = new QTableWidget(Tabs);
            volumes_->setColumnCount(6);
            volumes_->setHorizontalHeaderLabels({tr("볼륨"), tr("파일 시스템"), tr("항목"), tr("수집 방식"), tr("상태"), tr("변경 감지")});
            volumes_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
            volumes_->setEditTriggers(QAbstractItemView::NoEditTriggers);
            volumes_->verticalHeader()->hide();
            Status->addRow(volumes_);
            auto* Rebuild = new QPushButton(tr("선택한 볼륨 다시 색인"), Tabs);
            Status->addRow(Rebuild);
            detail_ = new QLabel(Tabs);
            detail_->setWordWrap(true);
            detail_->setTextInteractionFlags(Qt::TextSelectableByMouse);
            Status->addRow(tr("저장 공간"), detail_);
            connect(Rebuild, &QPushButton::clicked, this, [this] {
                const auto* Root = volumes_->item(volumes_->currentRow(), 0);
                if (Root) maintenance("rebuild", Root->text());
            });
            auto* Scope = page(Tabs, tr("색인 범위"), 1);
            automatic_ = check(Scope, tr("새 고정 볼륨 자동 추가"));
            removable_ = check(Scope, tr("이동식 볼륨 포함"));
            hidden_ = check(Scope, tr("숨김·시스템 파일 포함"));
            included_ = list(Scope, tr("포함할 볼륨 GUID"));
            excludedVolumes_ = list(Scope, tr("제외할 볼륨 GUID"));
            excluded_ = list(Scope, tr("제외할 폴더 또는 패턴"));
            auto* Content = page(Tabs, tr("내용 색인"), Tabs->count());
            bodies_ = check(Content, tr("파일 내용 검색 사용"));
            office_ = check(Content, tr("Office · PDF · HWP 문서 포함"));
            roots_ = list(Content, tr("내용을 색인할 폴더"));
            contentExclude_ = list(Content, tr("제외 폴더"));
            maxKb_ = number(Content, tr("파일 크기 상한"), 1, 16384, tr(" KiB"));
            auto* Refresh = new QPushButton(tr("지금 내용 색인 갱신"), Tabs);
            Content->addRow(Refresh);
            connect(Refresh, &QPushButton::clicked, this, [this] { maintenance("content", {}); });
            auto* Advanced = page(Tabs, tr("고급"), Tabs->count());
            wait_ = check(Advanced, tr("NTFS 변경 시 저널 바로 읽기"));
            sdk2_ = check(Advanced, tr("Everything SDK2 창 사용"));
            sdk3_ = check(Advanced, tr("Everything SDK3 파이프 사용"));
            instance_ = new QLineEdit(Advanced->parentWidget());
            instance_->setMaxLength(64);
            Advanced->addRow(tr("Everything 인스턴스 이름"), instance_);
            connect(instance_, &QLineEdit::textEdited, this, [this] { mark(); });
            priority_ = new QComboBox(Advanced->parentWidget());
            priority_->addItem(tr("낮음"), "low"); priority_->addItem(tr("보통"), "normal");
            Advanced->addRow(tr("최초 색인 우선순위"), priority_);
            connect(priority_, &QComboBox::activated, this, [this] { mark(); });
            logLevel_ = new QComboBox(Advanced->parentWidget());
            logLevel_->addItem(tr("보통"), "normal"); logLevel_->addItem(tr("오류만"), "error"); logLevel_->addItem(tr("기록 안 함"), "off");
            Advanced->addRow(tr("로그 수준"), logLevel_);
            connect(logLevel_, &QComboBox::activated, this, [this] { mark(); });
            auto* Log = new QPushButton(tr("로그 열기"), Tabs);
            Advanced->addRow(Log);
            connect(Log, &QPushButton::clicked, this, [this] {
                const auto Path = QDir(dataPath_).filePath("hc-indexd.log");
                if (!dataPath_.isEmpty() && QFileInfo(Path).isFile()) QDesktopServices::openUrl(QUrl::fromLocalFile(Path));
            });
            threads_ = number(Advanced, tr("폴더 수집 스레드"), 0, 64);
            threads_->setSpecialValueText(tr("자동"));
            active_ = number(Advanced, tr("활동 중 반영 주기"), 20, 60000, tr(" ms"));
            idle_ = number(Advanced, tr("유휴 반영 주기"), 20, 300000, tr(" ms"));
            merge_ = number(Advanced, tr("세그먼트 병합 기준"), 1, 5000000, tr("건"));
            for (auto* Page : pages_) Page->setEnabled(false);
        }
        void Refresh()
        {
            IndexClient Client;
            const auto Stats = Client.Request(Message::Stats, {}, 200);
            const auto StateData = Stats ? QJsonDocument::fromJson(*Stats).object() : QJsonObject{};
            const auto Volumes = StateData["volumes"].toArray();
            qint64 SegmentBytes = 0;
            volumes_->setRowCount(int(Volumes.size()));
            for (int I = 0; I < Volumes.size(); ++I) {
                const auto V = Volumes[I].toObject();
                const auto State = V["state"].toString();
                const auto Label = State == "ready" ? tr("준비됨") : State == "building" ? tr("구축 중") : State == "stale" ? tr("갱신 필요")
                    : State == "catching-up" ? tr("변경 반영 중") : State == "offline" ? tr("분리됨") : tr("오류");
                SegmentBytes += V["segmentBytes"].toInteger();
                const auto Collector = V["collector"].toString();
                const QStringList Cells{V["root"].toString(), V["filesystem"].toString(), V.contains("entries") ? QString::number(V["entries"].toInteger()) : QStringLiteral("—"),
                    Collector == "mft" ? QStringLiteral("MFT") : Collector.isEmpty() ? QString{} : tr("폴더 열거"), Label,
                    V["tracking"].toString() == "usn" ? tr("USN 저널") : tr("디렉터리 알림")};
                for (int J = 0; J < Cells.size(); ++J) volumes_->setItem(I, J, new QTableWidgetItem(Cells[J]));
            }
            dataPath_ = StateData["data"].toString();
            if (StateData.contains("data")) {
                const auto Content = StateData["content"].toObject();
                const auto Locale = QLocale();
                detail_->setText(tr("이름 색인 %1 · 내용 색인 %2 (%3개 문서)\n%4")
                    .arg(Locale.formattedDataSize(SegmentBytes), Locale.formattedDataSize(Content["bytes"].toInteger()),
                        Locale.toString(Content["documents"].toInteger()), QDir::toNativeSeparators(StateData["data"].toString())));
            } else detail_->setText(QStringLiteral("—"));
            if (dirty_) return;
            const bool ServiceMode = UserStartupMode() == StartupMode::Service;
            auto Reply = Client.Request(Message::GetConfig, {}, 200);
            if (ServiceMode && Stats) {
                IndexConfig Config(QDir(QCoreApplication::applicationDirPath()).filePath("HyperIndexer.json"));
                if (Config.Load()) Reply = QJsonDocument(Config.Value()).toJson(QJsonDocument::Compact);
            }
            sdk2_->setToolTip(ServiceMode
                ? tr("서비스 모드에서는 로그온한 세션마다 도우미(hc-indexd evbridge)가 창을 엽니다. 실제 Everything과 같이 권한을 "
                     "확인하지 않으므로 그 데스크톱의 프로그램은 색인된 모든 파일 이름을 받을 수 있습니다. "
                     "SDK3 파이프와 HC 검색은 계속 호출한 사용자의 권한으로 거릅니다.")
                : tr("같은 로그온 세션의 프로그램에 사용자 색인을 제공합니다."));
            for (auto* Page : pages_) Page->setEnabled(Reply.has_value());
            if (!Reply) return;
            base_ = QJsonDocument::fromJson(*Reply).object();
            loading_ = true;
            const auto V = base_["volumes"].toObject(), C = base_["content"].toObject(), T = base_["tracking"].toObject();
            automatic_->setChecked(V["auto"].toBool());
            removable_->setChecked(V["removable"].toBool());
            hidden_->setChecked(base_["hiddenAndSystem"].toBool());
            put(included_, V["include"]); put(excludedVolumes_, V["exclude"]); put(excluded_, base_["exclude"]);
            bodies_->setChecked(C["enabled"].toBool());
            office_->setChecked(C["office"].toBool());
            wait_->setChecked(T["ntfsWait"].toBool());
            const auto Compat = base_["compatibility"].toObject();
            sdk2_->setChecked(Compat["sdk2"].toBool());
            sdk3_->setChecked(Compat["sdk3"].toBool());
            instance_->setText(Compat["instance"].toString());
            put(roots_, C["roots"]); put(contentExclude_, C["exclude"]); maxKb_->setValue(C["maxFileKb"].toInt());
            logLevel_->setCurrentIndex(logLevel_->findData(base_["log"].toObject()["level"].toString()));
            priority_->setCurrentIndex(priority_->findData(base_["initialPriority"].toString()));
            threads_->setValue(base_["threads"].toInt()); active_->setValue(T["refsActiveMs"].toInt()); idle_->setValue(T["refsIdleMs"].toInt());
            merge_->setValue(base_["merge"].toObject()["deltaEntries"].toInt());
            loading_ = false;
        }
        bool Save()
        {
            if (!dirty_) return true;
            IndexClient Client;
            const bool ServiceMode = UserStartupMode() == StartupMode::Service;
            if (!ServiceMode) {
                const auto Actual = Client.Request(Message::GetConfig, {}, 500);
                if (!Actual || QJsonDocument::fromJson(*Actual).object() != base_) return false;
            }
            auto Next = base_;
            auto V = Next["volumes"].toObject(), C = Next["content"].toObject(), T = Next["tracking"].toObject(), M = Next["merge"].toObject();
            V["auto"] = automatic_->isChecked(); V["removable"] = removable_->isChecked();
            V["include"] = lines(included_); V["exclude"] = lines(excludedVolumes_); Next["volumes"] = V;
            Next["hiddenAndSystem"] = hidden_->isChecked(); Next["exclude"] = lines(excluded_);
            C["enabled"] = bodies_->isChecked(); C["roots"] = lines(roots_); C["exclude"] = lines(contentExclude_); C["maxFileKb"] = maxKb_->value();
            Next["log"] = QJsonObject{{"level", logLevel_->currentData().toString()}};
            Next["initialPriority"] = priority_->currentData().toString();
            C["office"] = office_->isChecked();
            T["ntfsWait"] = wait_->isChecked();
            Next["compatibility"] = QJsonObject{{"sdk2", sdk2_->isChecked()}, {"sdk3", sdk3_->isChecked()}, {"instance", instance_->text().trimmed()}};
            Next["content"] = C; Next["threads"] = threads_->value();
            T["refsActiveMs"] = active_->value(); T["refsIdleMs"] = idle_->value(); Next["tracking"] = T;
            M["deltaEntries"] = merge_->value(); Next["merge"] = M;
            if (ServiceMode) {
                if (!ApplyIndexAdmin("index.settings", {{"expected", base_}, {"config", Next}})) return false;
            } else if (!Client.Request(Message::SetConfig, QJsonDocument(Next).toJson(QJsonDocument::Compact), 3000)) return false;
            base_ = Next;
            dirty_ = false;
            return true;
        }
    private:
        void maintenance(const QString& Action, const QString& Root)
        {
            const bool Applied = UserStartupMode() == StartupMode::Service ?
                ApplyIndexAdmin("index.maintenance", {{"action", Action}, {"root", Root}}) :
                IndexClient().Request(Action == "rebuild" ? Message::RebuildVolume : Message::RefreshContent, Root.toUtf8(), 3000).has_value();
            detail_->setText(Applied ? tr("색인 갱신을 요청했습니다.") : tr("색인 갱신을 요청할 수 없습니다."));
        }
        void mark() { if (!loading_) { dirty_ = true; changed_(); } }
        QFormLayout* page(QTabWidget* Tabs, const QString& Label, int At)
        {
            auto* Widget = new QWidget(Tabs);
            Tabs->insertTab(At, Widget, Label);
            pages_.append(Widget);
            return new QFormLayout(Widget);
        }
        QCheckBox* check(QFormLayout* Form, const QString& Label)
        {
            auto* Box = new QCheckBox(Label, Form->parentWidget()); Form->addRow(Box);
            connect(Box, &QCheckBox::toggled, this, [this] { mark(); });
            return Box;
        }
        QSpinBox* number(QFormLayout* Form, const QString& Label, int Min, int Max, const QString& Suffix = {})
        {
            auto* Box = new QSpinBox(Form->parentWidget()); Box->setRange(Min, Max); Box->setSuffix(Suffix); Form->addRow(Label, Box);
            connect(Box, &QSpinBox::valueChanged, this, [this] { mark(); });
            return Box;
        }
        QPlainTextEdit* list(QFormLayout* Form, const QString& Label)
        {
            auto* Edit = new QPlainTextEdit(Form->parentWidget()); Edit->setMaximumHeight(78);
            Edit->setPlaceholderText(tr("한 줄에 한 항목")); Form->addRow(Label, Edit);
            connect(Edit, &QPlainTextEdit::textChanged, this, [this] { mark(); });
            return Edit;
        }
        static QJsonArray lines(QPlainTextEdit* Edit)
        {
            QStringList Items;
            for (const auto& Line : Edit->toPlainText().split('\n')) if (!Line.trimmed().isEmpty()) Items.append(Line.trimmed());
            Items.removeDuplicates();
            return QJsonArray::fromStringList(Items);
        }
        static void put(QPlainTextEdit* Edit, const QJsonValue& Values)
        {
            QStringList Lines;
            for (const auto& V : Values.toArray()) Lines.append(V.toString());
            Edit->setPlainText(Lines.join('\n'));
        }
        std::function<void()> changed_;
        QList<QWidget*> pages_;
        QTableWidget* volumes_;
        QCheckBox *automatic_, *removable_, *hidden_, *bodies_, *office_, *wait_, *sdk2_, *sdk3_;
        QLineEdit* instance_;
        QComboBox *priority_, *logLevel_;
        QString dataPath_;
        QLabel* detail_;
        QPlainTextEdit *included_, *excludedVolumes_, *excluded_, *roots_, *contentExclude_;
        QSpinBox *active_, *idle_, *merge_, *threads_, *maxKb_;
        QJsonObject base_;
        bool dirty_ = false, loading_ = false;
    };
}
