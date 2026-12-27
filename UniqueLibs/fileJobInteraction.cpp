#include "stdafx.h"
#include "fileJobInteraction.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "productFont.hpp"
#include <fmstyle/ThemeManager.h>
#include <QDir>
#include "fileOperationErrorText.hpp"
#include "errorPanelView.hpp"

/// UIs
#include "qtDialogFrame.hpp"
#include "qtPathRow.hpp"

/// 고유 라이브러리
#include "fileIconService.hpp"
#include "fileBatchOperations.hpp"
#include "recycle/recycleBin.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCheckBox>
#include <QCloseEvent>
#include <QDateTime>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QImageReader>
#include <QLabel>
#include <QKeyEvent>
#include <QShowEvent>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QScreen>
#include <QResizeEvent>
#include <QShortcut>
#include <QThreadPool>
#include <QtConcurrent>
#include <limits>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogFooter.h>

namespace hc::ui
{
    using namespace operations;
    namespace
    {
        class ActionButton final : public fm::ui::Button
        {
        public:
            using fm::ui::Button::Button;
            void SetCaution(bool Caution) { caution_ = Caution; update(); }
        protected:
            void paintEvent(QPaintEvent* Event) override
            {
                fm::ui::Button::paintEvent(Event);
                // Keep the theme's native focus outline visible on keyboard selection.
                if (!caution_ || !isEnabled() || hasFocus()) return;
                QPainter Painter(this); Painter.setRenderHint(QPainter::Antialiasing);
                Painter.setPen(QPen(fm::style::themeColorsFor(this)[fm::style::Token::Warn], 1.5));
                Painter.setBrush(Qt::NoBrush); Painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 5, 5);
            }
        private:
            bool caution_ = false;
        };

        // Keep scope groups intact and give each row at most two full-width actions.
        // Long translated labels wrap the row, never the button text.
        class ActionLayout final : public QLayout
        {
        public:
            explicit ActionLayout(QWidget* Parent) : QLayout(Parent) { setContentsMargins(0, 0, 0, 0); setSpacing(8); }
            ~ActionLayout() override { while (auto* Item = takeAt(0)) delete Item; }
            void addItem(QLayoutItem* Item) override { items_.append(Item); invalidate(); }
            int count() const override { return int(items_.size()); }
            QLayoutItem* itemAt(int Index) const override { return items_.value(Index); }
            QLayoutItem* takeAt(int Index) override { if (Index < 0 || Index >= count()) return nullptr; auto* Item = items_.takeAt(Index); invalidate(); return Item; }
            Qt::Orientations expandingDirections() const override { return Qt::Horizontal; }
            bool hasHeightForWidth() const override { return true; }
            int heightForWidth(int Width) const override { return arrange(QRect(0, 0, Width, 0), false); }
            QSize minimumSize() const override { QSize Size; for (auto* Item : items_) if (!Item->isEmpty()) Size = Size.expandedTo(Item->minimumSize()); return Size; }
            QSize sizeHint() const override { return minimumSize(); }
            void setGeometry(const QRect& Rect) override { QLayout::setGeometry(Rect); arrange(Rect, true); }
        private:
            int arrange(const QRect& Rect, bool Apply) const
            {
                int Top = Rect.top(), Width = 0, Height = 0;
                QList<QLayoutItem*> Row;
                const auto Flush = [&] {
                    int Left = Rect.left();
                    int Extra = Row.isEmpty() ? 0 : qMax(0, Rect.width() - Width) / int(Row.size());
                    for (auto* Item : Row) {
                        const auto Size = Item->sizeHint().expandedTo(Item->minimumSize()).boundedTo(Item->maximumSize());
                        if (Apply) Item->setGeometry(QRect(Left, Top, Size.width() + Extra, Height));
                        Left += Size.width() + Extra + spacing();
                    }
                };
                for (auto* Item : items_) {
                    if (Item->isEmpty()) continue;
                    const auto Size = Item->sizeHint().expandedTo(Item->minimumSize()).boundedTo(Item->maximumSize());
                    if (Width && (Row.size() == 2 || Width + spacing() + Size.width() > Rect.width())) { Flush(); Top += Height + spacing(); Row.clear(); Width = Height = 0; }
                    if (Width) Width += spacing(); Width += Size.width(); Height = qMax(Height, Size.height()); Row.append(Item);
                }
                Flush(); return Top - Rect.top() + Height;
            }
            QList<QLayoutItem*> items_;
        };
        QString Display(const std::string& Value)
        {
            const auto At = storage::ParseLocator(Value);
            if (!At.HasValue()) return QString::fromStdString(Value);
            auto Result = QString::fromStdString(At.Value().root_);
            for (const auto& Hop : At.Value().nesting_) Result += " > " + QString::fromStdString(Hop.entry_);
            Result = QDir::toNativeSeparators(Result);
            return At.Value().nesting_.empty() ? recycle::DisplayPath(Result) : Result;
        }
        QString Native(const std::string& Value)
        {
            const auto At = storage::ParseLocator(Value);
            if (At.HasValue()) {
                if (At.Value().kind_ != storage::LocatorKind::Local && At.Value().kind_ != storage::LocatorKind::Smb) return {};
                return QString::fromStdString(At.Value().root_);
            }
            const auto Path = QString::fromStdString(Value);
            return Path.startsWith("\\\\") || (Path.size() > 2 && Path[1] == ':') ? Path : QString{};
        }
        struct Preview { QString facts_; QImage image_; };
        QThreadPool* PreviewPool()
        {
            static QPointer<QThreadPool> Pool;
            if (!Pool) { Pool = new QThreadPool(qApp); Pool->setMaxThreadCount(2); Pool->setObjectName("hc.jobs.previewPool"); }
            return Pool;
        }
    }

    FileJobInteraction::FileJobInteraction(JobSnapshot Snapshot, QString Operation, Reply Answer,
        std::function<void()> SavedPasswords, std::function<void()> Details, QWidget* Parent)
        : QDialog(Parent), snapshot_(std::move(Snapshot)), answer_(std::move(Answer)), savedPasswords_(std::move(SavedPasswords)), details_(std::move(Details))
    {
        setObjectName("hc.jobs.interaction"); setProperty("hc.jobs.id", QString::fromStdString(snapshot_.id_));
        setProperty("hc.jobs.requestId", QString::fromStdString(snapshot_.interaction_->id_));
        setWindowModality(Qt::NonModal); setAttribute(Qt::WA_DeleteOnClose);
        const auto RefreshFont = [this] { setFont(hc::theme::ScaledDialogFont(16.0 / 15)); };
        RefreshFont();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, RefreshFont);
        const auto& Request = *snapshot_.interaction_;
        if (Operation.isEmpty()) Operation = tr("파일 작업");
        const auto Kind = Request.kind_;
        const bool Password = Kind == InteractionKind::Password;
        const auto Source = !Request.source_.empty() ? Request.source_ : !snapshot_.progress_.source_.empty() ? snapshot_.progress_.source_ : snapshot_.metadata_.source_;
        const auto Destination = !Request.destination_.empty() ? Request.destination_ : !snapshot_.progress_.destination_.empty() ? snapshot_.progress_.destination_ : snapshot_.metadata_.destination_;
        originalName_ = QFileInfo(Display(Destination)).fileName();
        const bool Disconnected = Kind == InteractionKind::RetryFailure && Request.reason_.starts_with("network-disconnected:");
        const bool InvalidName = Request.reason_ == "windows-name-invalid";
        const bool Collision = Request.reason_ == "windows-name-collision";
        headingText_ = InvalidName ? tr("Windows에서 사용할 수 없는 이름입니다.")
            : Collision ? tr("Windows에서 같은 이름으로 보이는 항목이 있습니다.")
            : Disconnected ? tr("원격 위치와의 연결이 끊겼습니다.") : Kind == InteractionKind::Overwrite ? tr("대상에 같은 이름의 항목이 있습니다.")
            : Kind == InteractionKind::Rename ? Request.reason_ == "destination-reserved"
                ? tr("다른 작업이 이 경로를 사용 중입니다. 다른 이름을 선택하거나 작업이 끝난 뒤 다시 입력하세요.")
                : tr("사용할 이름이 이미 있습니다. 다른 이름을 지정하세요.")
            : Password ? tr("압축 파일의 비밀번호를 입력하세요.")
            : Kind == InteractionKind::DeleteConfirmation ? Request.reason_ == "confirm-recycle-delete" ? tr("선택한 항목을 휴지통으로 이동하시겠습니까?") : tr("선택한 항목을 삭제하시겠습니까?")
            : Kind == InteractionKind::ReadOnlyRemoval ? tr("읽기 전용 항목의 삭제를 허용하시겠습니까?")
            : Kind == InteractionKind::Elevation ? has(InteractionChoice::CopyOnly) ? tr("대상에 저장했지만 원본을 제거하지 못했습니다.") : Request.reason_ == "win32:5" ? tr("Windows에서 파일 접근을 거부했습니다.") : tr("작업을 완료하지 못했습니다.")
            : tr("작업을 계속할 수 없습니다.");
        messageText_ = InvalidName || Collision ? tr("이 PC에 저장할 다른 이름을 입력하거나 이 항목을 건너뛰세요. 서버의 원래 이름은 바뀌지 않습니다.")
            : Disconnected ? tr("연결을 복구한 뒤 다시 시도를 누르면 중단된 지점부터 계속합니다.")
            : Kind == InteractionKind::Overwrite ? tr("원본과 기존 대상을 확인하고 처리 방법을 선택하세요.")
            : Kind == InteractionKind::DeleteConfirmation ? Request.reason_ == "confirm-recycle-delete" ? tr("Windows 휴지통으로 이동합니다.") : tr("휴지통으로 이동하지 않습니다. 이미 삭제한 항목은 취소로 복원되지 않습니다.")
            : Kind == InteractionKind::ReadOnlyRemoval ? tr("삭제 허용은 현재 항목만 처리합니다. 건너뛰면 항목을 남겨두고 계속합니다.")
            : Password ? Request.passwordAttempt_ > 1 ? tr("비밀번호가 맞지 않습니다. 다시 입력하거나 저장된 비밀번호를 선택하세요.") : tr("입력한 비밀번호는 작업 기록에 표시하지 않습니다.")
            : Kind == InteractionKind::RetryFailure && Request.reason_.starts_with("file-in-use:") ? tr("다른 프로그램에서 항목을 사용하고 있습니다. 파일을 닫은 뒤 다시 시도하세요.")
            : Kind == InteractionKind::RetryFailure && Request.reason_.starts_with("delete-failure:") ? FileOperationErrorText(Request.reason_.substr(15))
                + (Request.reason_ == "delete-failure:win32:5" ? tr("\n파일을 사용 중이거나 삭제 대기 중일 때도 이 오류가 발생할 수 있습니다. 파일 사용 정보를 확인한 뒤 다시 시도하세요.") : QString{}) + tr("\n건너뛰면 해당 항목을 남겨두고 나머지 삭제를 계속합니다. 모두 건너뛰기는 현재 삭제 작업의 후속 오류에도 적용됩니다.")
            : Kind == InteractionKind::Elevation ? FileOperationErrorText(Request.reason_) + (has(InteractionChoice::Elevate) ? tr("\n관리자 권한으로 다시 시도할 수 있습니다.") + (has(InteractionChoice::ElevateAll) ? tr("\n모두 재시도는 현재 작업에서 이후 발생하는 오류에도 적용됩니다.") : QString{}) : tr("\n허용된 방법으로 다시 시도하거나 작업을 취소하세요.")) : hc::ui::ErrorText(Request.reason_);
        if (Kind == InteractionKind::Overwrite && snapshot_.metadata_.kind_ == JobKind::RecycleRestore) {
            headingText_ = tr("원래 위치에 같은 이름의 항목이 있습니다.");
            const auto Dot = originalName_.lastIndexOf('.'); const auto Split = Dot > 0 ? Dot : originalName_.size();
            const auto& Progress = snapshot_.progress_;
            messageText_ = Progress.itemsDone_ && Progress.plannedItems_ && *Progress.plannedItems_ > 1 && *Progress.itemsDone_ < *Progress.plannedItems_
                ? tr("휴지통에서 복원 · %1개 중 %2번째").arg(*Progress.plannedItems_).arg(*Progress.itemsDone_ + 1) + '\n' : QString{};
            if (has(InteractionChoice::RenameIncoming))
                messageText_ += tr("둘 다 남기면 복원한 항목의 이름이 ‘%1’처럼 됩니다.").arg(originalName_.left(Split) + " (2)" + originalName_.mid(Split));
        }
        setWindowTitle(Operation + (Kind == InteractionKind::Overwrite || Kind == InteractionKind::Rename ? tr(" · 이름 충돌") : Password ? tr(" · 비밀번호 입력") : tr(" · 응답 필요")));
        QString ErrorDetails;
        std::optional<hc::ui::ErrorScreen> ErrorScreen;
        if (Kind == InteractionKind::Elevation || Kind == InteractionKind::RetryFailure) {
            auto Code = QString::fromStdString(Request.reason_);
            for (const auto* Prefix : {"delete-failure:", "file-in-use:", "network-disconnected:"})
                if (Code.startsWith(QLatin1String(Prefix))) Code.remove(0, qsizetype(qstrlen(Prefix)));
            const auto Presented = DescribeError(Code);
            if (!Code.isEmpty()) {
                ErrorDetails = Presented.MessageWithCode();
                messageText_.replace(Presented.Text(), Presented.recovery_);
                // 오류 화면(Carbon 시안 결정 8): 원인은 한국어 문장, 코드 · OS 원문 · 경로는 접힌 세부 정보에만. 회복 안내는 아래 글 그대로.
                ErrorScreen = hc::ui::DescribeFileJobScreen(Presented, tr("처리"), {}, 1, Display(Destination), 0, false, false);
                ErrorScreen->hint_.clear(); ErrorScreen->impact_.clear();
            }
            if (snapshot_.metadata_.kind_ == JobKind::MakeLink) {
                messageText_ = Presented.recovery_;
                if (Presented.domain_ == ErrorDomain::Win32
                    && Presented.nativeCode_ == ERROR_CLOUD_FILE_INCOMPATIBLE_HARDLINKS)
                    messageText_ += tr("\n클라우드 동기화 정책과 호환되지 않는 하드링크입니다. 작업을 취소한 뒤 소프트링크를 선택하거나, 동기화 서비스가 허용하는 위치를 사용하세요.");
            }
        }
        auto* Layout = new QVBoxLayout(this); Layout->setSpacing(16); Layout->setAlignment(Qt::AlignTop);
        heading_ = new QLabel(headingText_, this); heading_->setObjectName("hc.jobs.interaction.heading"); heading_->setWordWrap(true); heading_->setTextFormat(Qt::PlainText);
        QFont HeadingFont; HeadingFont.setWeight(QFont::DemiBold); heading_->setFont(HeadingFont); Layout->addWidget(heading_);
        if (ErrorScreen) {
            auto* Panel = new fm::ui::ErrorPanel(fm::ui::ErrorPanel::Dialog, this); Panel->setObjectName("hc.jobs.errorDetails");
            hc::ui::ApplyErrorScreen(Panel, *ErrorScreen);
            Layout->addWidget(Panel);
        } else if (!ErrorDetails.isEmpty()) {
            auto* Text = new QLabel(ErrorDetails, this); Text->setObjectName("hc.jobs.errorDetails.text");
            Text->setTextFormat(Qt::PlainText); Text->setWordWrap(true);
            Text->setTextInteractionFlags(Qt::TextSelectableByMouse); Text->setFocusPolicy(Qt::NoFocus);
            Layout->addWidget(Text);
        }
        message_ = new QLabel(messageText_.trimmed(), this); message_->setWordWrap(true); message_->setTextFormat(Qt::PlainText);
        Layout->addWidget(message_); message_->setVisible(!message_->text().isEmpty());
        content_ = new QWidget(this); body_ = new QVBoxLayout(content_); body_->setContentsMargins(0, 0, 0, 0); body_->setSpacing(14); Layout->addWidget(content_);
        if (!Source.empty()) endpoint(tr("원본"), Source, "source");
        if (!Destination.empty() && Source != Destination) endpoint(tr("대상"), Destination, "destination");
        if (snapshot_.progress_.plannedItems_ && Kind == InteractionKind::DeleteConfirmation) {
            auto* Count = new QLabel(tr("선택한 항목 %1개").arg(*snapshot_.progress_.plannedItems_), content_); body_->addWidget(Count);
        }
        auto* NameLabel = new QLabel(Password ? tr("비밀번호(&P)") : tr("새 이름(&N)"), content_);
        editor_ = new QLineEdit(content_); editor_->setObjectName("hc.jobs.newName"); editor_->setAccessibleName(Password ? tr("압축 파일 비밀번호") : tr("충돌한 항목의 새 이름")); NameLabel->setBuddy(editor_);
        editor_->setEchoMode(Password ? QLineEdit::Password : QLineEdit::Normal); editor_->setMaxLength(Password ? 4096 : 255);
        NameLabel->setVisible(Password); editor_->setVisible(Password); body_->addWidget(NameLabel); body_->addWidget(editor_);
        NameLabel->setObjectName("hc.jobs.newNameLabel");
        if (Password) {
            auto* Show = new QCheckBox(tr("비밀번호 표시(&V)"), content_); Show->setObjectName("hc.jobs.showPassword"); body_->addWidget(Show);
            connect(Show, &QCheckBox::toggled, this, [this](bool Checked) { editor_->setEchoMode(Checked ? QLineEdit::Normal : QLineEdit::Password); });
        }
        validation_ = new QLabel(content_); validation_->setObjectName("hc.jobs.interaction.error"); validation_->setTextFormat(Qt::PlainText); validation_->setWordWrap(true); validation_->hide(); body_->addWidget(validation_);
        connect(editor_, &QLineEdit::textChanged, this, [this] { validate(); });
        connect(editor_, &QLineEdit::returnPressed, this, [this, Password] { if (apply_ && apply_->isEnabled()) choose(Password ? InteractionChoice::Confirm : InteractionChoice::Rename); });
        DialogFrameOptions Frame; Frame.title_ = windowTitle();
        if (Kind == InteractionKind::ReadOnlyRemoval) Frame.title_ = tr("읽기 전용 항목 삭제");
        else if (Kind == InteractionKind::Elevation) Frame.title_ = has(InteractionChoice::CopyOnly)
            ? tr("이동한 파일의 원본 제거 실패") : tr("파일 작업 권한 오류");
        else if (Kind == InteractionKind::RetryFailure) Frame.title_ = Operation + tr(" · 작업 오류");
        Frame.glyph_ = Password ? fm::ui::glyph::Info : fm::ui::glyph::Warning;
        auto* Footer = ApplyDialogFrame(this, Frame);
        if (auto* Header = findChild<fm::ui::DialogHeader*>("hc.dialog.header"))
            Header->setTone(Password ? fm::ui::DialogHeader::Info : fm::ui::DialogHeader::Warn);
        delete Footer->takeAt(0);
        auto* FooterWidget = new QWidget(Footer->parentWidget()); footer_ = new QVBoxLayout(FooterWidget); footer_->setContentsMargins(0, 0, 0, 0); footer_->setSpacing(8); Footer->addWidget(FooterWidget);
        rebuildActions();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, [this] {
            QTimer::singleShot(0, this, [this] { fitToContents(); });
        });
        if (Kind == InteractionKind::Rename) editName();
        setMinimumWidth(420); resize(screen() ? qMin(760, screen()->availableGeometry().width() - 32) : 760, height()); fitToContents();
    }

    bool FileJobInteraction::Matches(const JobSnapshot& Snapshot) const
    {
        return !replied_ && !dismissed_ && Snapshot.state_ == JobState::WaitingForUser && !Snapshot.cancelRequested_
            && Snapshot.interaction_ && IsRequest(Snapshot.id_, Snapshot.interaction_->id_);
    }
    bool FileJobInteraction::IsRequest(const std::string& Id, const std::string& Request) const
    {
        return snapshot_.id_ == Id && snapshot_.interaction_->id_ == Request;
    }
    bool FileJobInteraction::has(InteractionChoice Choice) const
    { return std::ranges::find(snapshot_.interaction_->choices_, Choice) != snapshot_.interaction_->choices_.end(); }
    void FileJobInteraction::Dismiss() { dismissed_ = true; if (editor_) editor_->clear(); close(); }
    void FileJobInteraction::SetError(const QString& Message) { replied_ = false; validation_->setText(Message); validation_->show(); }

    void FileJobInteraction::endpoint(const QString& Role, const std::string& Value, const char* Name)
    {
        const auto Path = Display(Value), NativePath = Native(Value);
        auto* Block = new QWidget(content_); Block->setObjectName("hc.jobs.interaction." + QString::fromLatin1(Name));
        auto* Row = new QHBoxLayout(Block); Row->setContentsMargins(0, 0, 0, 0); Row->setSpacing(16);
        auto* Text = new QWidget(Block); auto* Lines = new QVBoxLayout(Text); Lines->setContentsMargins(0, 0, 0, 0); Lines->setSpacing(3);
        const auto Add = [&](const QString& Value) { auto* Label = new QLabel(Value, Text); Label->setTextFormat(Qt::PlainText); Label->setWordWrap(true); Label->setMinimumWidth(0); Label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); Label->setToolTip(Path); Lines->addWidget(Label); return Label; };
        auto* RoleLabel = new QLabel(Role, Block); RoleLabel->setFixedWidth(64); RoleLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft); RoleLabel->setWordWrap(true); Row->addWidget(RoleLabel);
        auto* Endpoint = new PathRow(Block->objectName() + ".endpoint", Text); Endpoint->SetPath(Path); Lines->addWidget(Endpoint);
        // 경로의 두 부분을 본문과 같은 크기로 맞추고 파일명 강조만 유지한다.
        const auto RefreshPath = [this, Endpoint] {
            Endpoint->PathLabel()->setFont(font());
            auto NameFont = font();
            NameFont.setWeight(QFont::DemiBold);
            Endpoint->NameLabel()->setFont(NameFont);
        };
        RefreshPath();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Endpoint, RefreshPath);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Endpoint, RefreshPath);
        auto* Facts = Add(NativePath.isEmpty() ? tr("가상 경로 · 크기와 수정 시각 확인 불가") : tr("크기와 수정 시각 확인 중..."));
        Row->addWidget(Text, 1);
        auto* Icon = new QLabel(Block); Icon->setObjectName(Block->objectName() + ".preview"); Icon->setFixedSize(104, 78); Icon->setAlignment(Qt::AlignCenter); Row->addWidget(Icon);
        auto& Icons = icons::FileIconService::Instance();
        icons::Request Query; Query.kind_ = icons::Kind::Associated; Query.path_ = NativePath; Query.extension_ = QFileInfo(Path).suffix(); Query.pixels_ = qRound(48 * devicePixelRatioF()); Query.virtual_ = NativePath.isEmpty();
        const auto UpdateIcon = [Icon, Query, Ratio = devicePixelRatioF()] {
            auto& Service = icons::FileIconService::Instance(); auto Value = Service.Read(Query, Icon);
            auto Pixmap = Value.pixmap_.isNull() ? Service.DefaultIcon(false, Query.pixels_, true, Icon) : Value.pixmap_;
            Pixmap.setDevicePixelRatio(Ratio); if (!Icon->property("hc.jobs.thumbnail").toBool()) Icon->setPixmap(Pixmap);
        };
        Icons.Subscribe(Icon, UpdateIcon); UpdateIcon();
        body_->addWidget(Block);
        if (NativePath.isEmpty()) return;
        const auto Pixels = QSize(qRound(104 * devicePixelRatioF()), qRound(78 * devicePixelRatioF()));
        auto* Watcher = new QFutureWatcher<Preview>(Block);
        connect(Watcher, &QFutureWatcher<Preview>::finished, Block, [this, Watcher, Facts, Icon, Ratio = devicePixelRatioF()] {
            const auto Value = Watcher->result(); Watcher->deleteLater(); Facts->setText(Value.facts_);
            if (!Value.image_.isNull()) { auto Pixmap = QPixmap::fromImage(Value.image_); Pixmap.setDevicePixelRatio(Ratio); Icon->setProperty("hc.jobs.thumbnail", true); Icon->setPixmap(Pixmap); }
            fitToContents();
        });
        Watcher->setFuture(QtConcurrent::run(PreviewPool(), [NativePath, Pixels] {
            Preview Result; QFileInfo Info(NativePath);
            if (!Info.exists()) { Result.facts_ = QObject::tr("파일 정보를 확인할 수 없습니다."); return Result; }
            Result.facts_ = Info.isDir() ? QObject::tr("폴더 · 수정 %1").arg(QLocale().toString(Info.lastModified(), QLocale::ShortFormat))
                : QObject::tr("크기 %1 (%2바이트) · 수정 %3").arg(QLocale().formattedDataSize(Info.size())).arg(Info.size()).arg(QLocale().toString(Info.lastModified(), QLocale::ShortFormat));
            if (!Info.isFile() || Info.size() > 64 * 1024 * 1024 || !QImageReader::supportedImageFormats().contains(Info.suffix().toLatin1().toLower())) return Result;
            QImageReader Reader(NativePath); Reader.setAutoTransform(true); const auto Size = Reader.size();
            if (!Size.isValid() || qint64(Size.width()) * Size.height() > 100000000) return Result;
            Reader.setScaledSize(Size.scaled(Pixels, Qt::KeepAspectRatio)); Result.image_ = Reader.read(); return Result;
        }));
    }

    QPushButton* FileJobInteraction::addButton(QLayout* Row, const QString& Text, const char* Name, std::function<void()> Clicked)
    {
        auto* Button = new ActionButton(Text, actions_); Button->setObjectName(QString::fromLatin1(Name));
        Button->setAutoDefault(false); Button->setDefault(false);
        Button->installEventFilter(this); Button->setFocusPolicy(Qt::StrongFocus);
        const auto ResizeButton = [Button] {
            Button->setFixedHeight(qMax(44, Button->fontMetrics().height() + 16));
            Button->setMinimumWidth(qMax(88, Button->sizeHint().width()));
        };
        ResizeButton();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Button, ResizeButton);
        Row->addWidget(Button); connect(Button, &QPushButton::clicked, this, std::move(Clicked)); return Button;
    }

    void FileJobInteraction::rebuildActions()
    {
        delete actions_; actions_ = new QWidget(this); actions_->setObjectName("hc.jobs.interaction.actions"); apply_ = nullptr;
        auto* Rows = new QVBoxLayout(actions_); Rows->setContentsMargins(0, 0, 0, 0); Rows->setSpacing(12); footer_->addWidget(actions_);
        const auto NewRow = [&](const QString& Title, const char* Name) -> QLayout* {
            auto* Group = new QWidget(actions_); Group->setObjectName(QString::fromLatin1(Name));
            auto* Layout = new QVBoxLayout(Group); Layout->setContentsMargins(0, 0, 0, 0); Layout->setSpacing(8);
            if (!Title.isEmpty()) {
                auto* Heading = new QLabel(Title, Group); Heading->setObjectName("hc.jobs.actions.heading"); QFont Font; Font.setWeight(QFont::DemiBold); Heading->setFont(Font);
                Heading->setMargin(8); Heading->setBackgroundRole(QPalette::AlternateBase); Heading->setAutoFillBackground(true);
                Layout->addWidget(Heading);
            }
            auto* Widget = new QWidget(Group); auto* Flow = new ActionLayout(Widget); Layout->addWidget(Widget); Rows->addWidget(Group); return Flow;
        };
        const bool Batch = !rename_ && (has(InteractionChoice::ConfirmAll) || has(InteractionChoice::ElevateAll)
            || has(InteractionChoice::ReplaceAll) || has(InteractionChoice::SkipAll));
        auto* Primary = NewRow(Batch ? tr("현재 항목") : QString{}, "hc.jobs.actions.current");
        const auto Add = [&](QLayout* Row, InteractionChoice Choice, const QString& Text) {
            if (!has(Choice)) return static_cast<QPushButton*>(nullptr);
            const auto Name = "hc.jobs.choice." + std::to_string(int(Choice));
            auto* Button = addButton(Row, Text, Name.c_str(), [this, Choice] { choose(Choice); });
            const auto Kind = snapshot_.interaction_->kind_;
            if (Choice == InteractionChoice::Elevate || Choice == InteractionChoice::ElevateAll) {
                SetElevationButtonIcon(Button);
                Button->setMinimumWidth(qMax(Button->minimumWidth(), Button->sizeHint().width()));
            }
            static_cast<ActionButton*>(Button)->SetCaution(Choice == InteractionChoice::Replace || Choice == InteractionChoice::ReplaceAll
                || Choice == InteractionChoice::ConfirmAll
                || (Choice == InteractionChoice::Confirm && (Kind == InteractionKind::ReadOnlyRemoval || Kind == InteractionKind::DeleteConfirmation)));
            return Button;
        };
        const auto Kind = snapshot_.interaction_->kind_;
        const bool KeepBoth = has(InteractionChoice::RenameIncomingAll);
        if (rename_) {
            const auto Label = snapshot_.metadata_.kind_ == JobKind::Copy ? tr("이 이름으로 복사(&O)")
                : snapshot_.metadata_.kind_ == JobKind::RecycleRestore ? tr("이 이름으로 복원(&O)")
                : snapshot_.metadata_.kind_ == JobKind::Move ? tr("이 이름으로 이동(&O)")
                : snapshot_.metadata_.kind_ == JobKind::MakeFile || snapshot_.metadata_.kind_ == JobKind::MakeDirectory ? tr("이 이름으로 만들기(&O)") : tr("이 이름으로 계속(&O)");
            apply_ = addButton(Primary, Label, "hc.jobs.renameApply", [this] { choose(InteractionChoice::Rename); });
            Add(Primary, InteractionChoice::Skip, tr("건너뛰기(&S)"));
            addButton(Primary, tr("이전으로(&B)"), "hc.jobs.renameBack", [this] { rename_ = false; editor_->hide(); findChild<QLabel*>("hc.jobs.newNameLabel")->hide(); rebuildActions(); });
        }
        else {
            const auto Confirm = Kind == InteractionKind::Password ? tr("확인(&O)") : Kind == InteractionKind::ReadOnlyRemoval ? tr("삭제 허용(&Y)")
                : snapshot_.interaction_->reason_ == "confirm-recycle-delete" ? tr("휴지통으로 이동(&Y)")
                : snapshot_.metadata_.kind_ == JobKind::ArchiveDelete ? tr("압축에서 삭제(&Y)") : tr("영구 삭제(&Y)");
            auto* ConfirmButton = Add(Primary, InteractionChoice::Confirm, Confirm);
            if (Kind == InteractionKind::Password) {
                apply_ = ConfirmButton;
                if (savedPasswords_) addButton(Primary, tr("저장된 비밀번호(&D)..."), "hc.jobs.savedPasswords", savedPasswords_);
            }
            // 휴지통 복원: 새 이름을 붙여 둘 다 남기는 쪽이 안전하므로 맨 앞에 두고 기본 단추로 쓴다.
            if (KeepBoth) Add(Primary, InteractionChoice::RenameIncoming, tr("둘 다 남기기(&B)"));
            Add(Primary, InteractionChoice::Replace, tr("덮어쓰기(&O)"));
            Add(Primary, InteractionChoice::Retry, has(InteractionChoice::CopyOnly) ? tr("원본 제거 다시 시도(&T)")
                : snapshot_.interaction_->reason_.starts_with("network-disconnected:") ? tr("이어서 다시 시도(&T)") : tr("다시 시도(&T)"));
            Add(Primary, InteractionChoice::Elevate, tr("관리자 권한으로 재시도(&E)..."));
            Add(Primary, InteractionChoice::CopyOnly, tr("복사만 완료(&O)"));
            Add(Primary, InteractionChoice::Skip, tr("건너뛰기(&S)"));
            if (has(InteractionChoice::Rename)) {
                const auto Name = "hc.jobs.choice." + std::to_string(int(InteractionChoice::Rename));
                addButton(Primary, tr("이름 변경(&R)..."), Name.c_str(), [this] { if (!editor_->text().isEmpty() && !editor_->isHidden()) choose(InteractionChoice::Rename); else editName(); });
            }
        }
        if (Batch) {
            auto* All = NewRow(tr("일괄 처리"), "hc.jobs.actions.batch");
            Add(All, InteractionChoice::RenameIncomingAll, tr("모두 둘 다 남기기(&W)"));
            Add(All, InteractionChoice::ConfirmAll, tr("모두 허용(&A)"));
            Add(All, InteractionChoice::ElevateAll, tr("모두 관리자 권한으로 재시도(&A)..."));
            Add(All, InteractionChoice::ReplaceAll, tr("모두 덮어쓰기(&A)"));
            Add(All, InteractionChoice::SkipAll, tr("모두 건너뛰기(&K)"));
            auto* Scope = new QLabel(Kind == InteractionKind::ReadOnlyRemoval
                ? tr("모두 허용은 현재 작업의 읽기 전용 항목에만 적용됩니다.")
                : tr("일괄 선택은 현재 작업에만 적용됩니다."), actions_);
            Scope->setObjectName("hc.jobs.actions.scope"); Scope->setWordWrap(true); Rows->addWidget(Scope);
        }
        auto* Utilities = new fm::ui::DialogFooter(actions_); Utilities->setObjectName("hc.jobs.actions.utilities");
        auto* Secondary = new QHBoxLayout(Utilities); Secondary->setContentsMargins(0, 12, 0, 0); Secondary->setSpacing(8);
        Rows->addWidget(Utilities);
        if (details_ && !rename_) addButton(Secondary, Kind == InteractionKind::Elevation ? tr("권한 오류 자세히(&P)...") : tr("파일 사용 정보(&L)..."),
            Kind == InteractionKind::Elevation ? "hc.jobs.permission" : "hc.jobs.fileLocks", details_);
        if (!rename_) {
            if (!KeepBoth && (has(InteractionChoice::RenameIncoming) || has(InteractionChoice::RenameExisting))) {
                auto* Options = addButton(Secondary, tr("옵션(&M)"), "hc.jobs.conflictOptions", [] {});
                auto* Menu = new QMenu(Options);
                if (has(InteractionChoice::RenameIncoming)) {
                    auto* Action = Menu->addAction(snapshot_.metadata_.kind_ == JobKind::MakeLink
                        ? tr("자동 이름 변경: 만들 링크(&F)") : tr("자동 이름 변경: 복사할 파일(&F)"));
                    connect(Action, &QAction::triggered, this, [this] { choose(InteractionChoice::RenameIncoming); });
                    new QShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("conflict.renameIncoming")), actions_, [this] { choose(InteractionChoice::RenameIncoming); });
                }
                if (has(InteractionChoice::RenameExisting)) {
                    auto* Action = Menu->addAction(tr("자동 이름 변경: 기존 대상 파일(&G)"));
                    connect(Action, &QAction::triggered, this, [this] { choose(InteractionChoice::RenameExisting); });
                    new QShortcut(QKeySequence(hc::defaults::AuxiliaryShortcut("conflict.renameExisting")), actions_, [this] { choose(InteractionChoice::RenameExisting); });
                }
                connect(Options, &QPushButton::clicked, this, [Options, Menu] {
                    const auto Size = Menu->sizeHint();
                    Menu->popup(Options->mapToGlobal(QPoint(Options->width() - Size.width(), -Size.height())));
                });
            }
        }
        Secondary->addStretch(1);
        addButton(Secondary, tr("작업 취소(&C)"), "hc.jobs.interaction.cancel", [this] { choose(InteractionChoice::Cancel); });
        // Expose the Enter action before the user starts keyboard navigation.
        auto* Default = apply_;
        if (!Default && KeepBoth)
            Default = findChild<QPushButton*>("hc.jobs.choice." + QString::number(int(InteractionChoice::RenameIncoming)));
        if (!Default && Kind == InteractionKind::Overwrite)
            Default = findChild<QPushButton*>("hc.jobs.choice." + QString::number(int(InteractionChoice::Replace)));
        if (!Default) Default = findChild<QPushButton*>("hc.jobs.choice." + QString::number(int(InteractionChoice::Skip)));
        if (!Default) Default = findChild<QPushButton*>("hc.jobs.interaction.cancel");
        if (Default) Default->setDefault(true);
        validate();
        if (layout()) fitToContents();
        if (isVisible()) QTimer::singleShot(0, this, [this] { focusAction(); });
    }

    void FileJobInteraction::editName()
    {
        rename_ = true; editor_->show(); findChild<QLabel*>("hc.jobs.newNameLabel")->show();
        if (editor_->text().isEmpty()) {
            const auto Dot = originalName_.lastIndexOf('.'); const auto Split = Dot > 0 ? Dot : originalName_.size();
            editor_->setText(originalName_.left(Split) + " (2)" + originalName_.mid(Split));
        }
        rebuildActions(); editor_->setFocus(); const auto Dot = editor_->text().lastIndexOf('.'); editor_->setSelection(0, Dot > 0 ? Dot : editor_->text().size());
    }
    void FileJobInteraction::validate()
    {
        if (!apply_) return;
        const bool Password = snapshot_.interaction_->kind_ == InteractionKind::Password;
        const auto Error = Password ? QString{} : filetools::NameError(editor_->text());
        const bool Same = !Password && editor_->text().compare(originalName_, Qt::CaseInsensitive) == 0;
        apply_->setEnabled(!editor_->text().isEmpty() && Error.isEmpty() && !Same);
        validation_->setText(Same ? tr("이미 사용 중인 이름입니다. 다른 이름을 입력하세요.") : Error);
        validation_->setVisible(!Password && (!Error.isEmpty() || Same));
    }
    void FileJobInteraction::choose(InteractionChoice Choice)
    {
        if (replied_ || dismissed_) return;
        if (Choice != InteractionChoice::Cancel && !has(Choice)) return;
        if ((rename_ && Choice == InteractionChoice::Rename) || (Choice == InteractionChoice::Confirm && snapshot_.interaction_->kind_ == InteractionKind::Password)) {
            validate(); if (apply_ && !apply_->isEnabled()) return;
        }
        const auto Value = Choice == InteractionChoice::Rename || (Choice == InteractionChoice::Confirm && snapshot_.interaction_->kind_ == InteractionKind::Password) ? editor_->text() : QString{};
        // The controller rechecks the job and request ID before accepting an answer.
        replied_ = true; answer_(Choice, Value);
    }
    void FileJobInteraction::focusAction()
    {
        if (dismissed_ || replied_ || !isVisible()) return;
        if (rename_ || snapshot_.interaction_->kind_ == InteractionKind::Password) { editor_->setFocus(Qt::OtherFocusReason); return; }
        for (auto* Button : actions_->findChildren<QPushButton*>())
            if (Button->isDefault() && Button->isEnabled()) { Button->setFocus(Qt::TabFocusReason); break; }
    }
    void FileJobInteraction::showEvent(QShowEvent* Event)
    {
        QDialog::showEvent(Event); focusAction();
        QTimer::singleShot(0, this, [this] { focusAction(); });
    }
    bool FileJobInteraction::eventFilter(QObject* Object, QEvent* Event)
    {
        auto* Button = qobject_cast<QPushButton*>(Object);
        if (Button && Event->type() == QEvent::KeyPress) {
            const auto* Key = static_cast<QKeyEvent*>(Event);
            const auto Code = Key->key();
            const auto Modifiers = Key->modifiers() & ~Qt::KeypadModifier;
            if (Modifiers == Qt::NoModifier && (Code == Qt::Key_Return || Code == Qt::Key_Enter)) { Button->click(); return true; }
            if (Modifiers == Qt::NoModifier && (Code == Qt::Key_Left || Code == Qt::Key_Right || Code == Qt::Key_Up || Code == Qt::Key_Down)) {
                auto Buttons = actions_->findChildren<QPushButton*>();
                Buttons.removeIf([this](auto* Candidate) { return !Candidate->isVisibleTo(this) || !Candidate->isEnabled(); });
                std::ranges::sort(Buttons, [this](auto* A, auto* B) {
                    const auto At = A->mapTo(this, QPoint{}), Bt = B->mapTo(this, QPoint{});
                    return At.y() == Bt.y() ? At.x() < Bt.x() : At.y() < Bt.y();
                });
                const auto Index = Buttons.indexOf(Button);
                if (Index >= 0 && !Buttons.isEmpty()) {
                    const auto Forward = Code == Qt::Key_Right || Code == Qt::Key_Down;
                    int Next = int((Index + (Forward ? 1 : Buttons.size() - 1)) % Buttons.size());
                    if (Code == Qt::Key_Up || Code == Qt::Key_Down) {
                        const auto Origin = Button->mapTo(this, Button->rect().center());
                        int Distance = std::numeric_limits<int>::max();
                        for (int I = 0; I < Buttons.size(); ++I) {
                            const auto Point = Buttons[I]->mapTo(this, Buttons[I]->rect().center());
                            const auto Dy = Point.y() - Origin.y();
                            if ((Forward && Dy > 0) || (!Forward && Dy < 0)) {
                                const auto Score = qAbs(Dy) * 10000 + qAbs(Point.x() - Origin.x());
                                if (Score < Distance) { Distance = Score; Next = I; }
                            }
                        }
                    }
                    auto* Focused = Buttons[Next];
                    // Dialog-level Enter follows arrow navigation as well.
                    // Name and password editors retain their Apply default.
                    if (!apply_) Focused->setDefault(true);
                    Focused->setFocus(Qt::TabFocusReason); return true;
                }
            }
        }
        return QDialog::eventFilter(Object, Event);
    }
    void FileJobInteraction::reject() { if (dismissed_) QDialog::reject(); else choose(InteractionChoice::Cancel); }
    void FileJobInteraction::closeEvent(QCloseEvent* Event)
    {
        // QWidget::close is already in progress when the caption X invokes this.
        // A nested controller Dismiss cannot close it again; accept this event.
        if (!dismissed_ && !replied_) choose(InteractionChoice::Cancel);
        if (dismissed_ || replied_) Event->accept(); else Event->ignore();
    }
    void FileJobInteraction::fitToContents()
    {
        if (fitting_ || !layout()) return;
        fitting_ = true; const auto Reset = qScopeGuard([this] { fitting_ = false; });
        const auto Maximum = screen() ? screen()->availableGeometry().height() - 40 : 1000;
        // 큰 글꼴에서 여러 줄로 접힌 단추가 다음 묶음에 가려지지 않도록 실제 너비로 잰다.
        auto* Body = findChild<QWidget*>("hc.dialog.body");
        auto* Footer = findChild<QWidget*>("hc.dialog.footer");
        if (!Body || !Footer || !actions_) return;
        // 보통 배치는 대화상자 골격 치수(종이색 = Carbon 시안: 본문 16 · 바닥 줄 64), 화면에 넘치면 위아래만 좁힌다.
        const auto Metrics = FrameMetrics(this);
        const auto Squeeze = [](QMargins Margins, bool Compact) { if (Compact) { Margins.setTop(4); Margins.setBottom(4); } return Margins; };
        const auto Measure = [&](bool Compact) {
            Body->layout()->setSpacing(Compact ? 5 : 16);
            body_->setSpacing(Compact ? 5 : 14);
            Body->layout()->setContentsMargins(Squeeze(Metrics.body_, Compact));
            Footer->layout()->setContentsMargins(Squeeze(Metrics.footer_, Compact));
            actions_->layout()->setSpacing(Compact ? 4 : 12);
            for (auto* Heading : actions_->findChildren<QLabel*>("hc.jobs.actions.heading")) {
                Heading->setMargin(Compact ? 2 : 8);
                Heading->parentWidget()->layout()->setSpacing(Compact ? 3 : 8);
            }
            Body->layout()->invalidate(); Body->layout()->activate();
            const auto Width = rect().marginsRemoved(layout()->contentsMargins()).marginsRemoved(Footer->layout()->contentsMargins()).width();
            actions_->layout()->invalidate();
            actions_->setMinimumHeight(qMax(0, actions_->layout()->totalHeightForWidth(qMax(1, Width))));
            // 바깥 배치가 이전 너비의 단추 높이를 기억하고 있으면 좁힌 창이 단추보다 작아진다.
            for (auto* Outer : {static_cast<QLayout*>(footer_), Footer->layout()}) { Outer->invalidate(); Outer->activate(); }
            layout()->invalidate(); layout()->activate();
            return layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width()) : layout()->totalSizeHint().height();
        };
        auto Height = Measure(false);
        if (Height > Maximum) Height = Measure(true);
        // totalMinimumSize evaluates wrapped children at their minimum width;
        // using that height here keeps the old narrow-window height after widening.
        const auto Target = qMin(Height, Maximum);
        setMinimumHeight(Target); resize(width(), Target);
    }
    void FileJobInteraction::resizeEvent(QResizeEvent* Event)
    {
        QDialog::resizeEvent(Event);
        if (Event->oldSize().width() != Event->size().width()) fitToContents();
    }
}
