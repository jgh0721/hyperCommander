#include "stdafx.h"
#include "comicBatchView.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicMatch.hpp"
#include "comicPanes.hpp"
#include "comicTable.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QHeaderView>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Card.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/SegmentedControl.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicBatchView, "hc.comic.batchView")

namespace hc::comic
{
    using fm::style::Token;
    using fm::ui::Button;
    using fm::ui::Label;
    using fm::ui::ProgressBar;
    using fm::ui::SegmentedControl;
    namespace glyph = fm::ui::glyph;
    namespace
    {
        constexpr int WorkHeight = 80, ListWidth = 416, WorkRole = Qt::UserRole + 1;
        QColor Shade(const QWidget* Of, Token Name) { return fm::style::themeColorsFor(Of)[Name]; }
        QString SizeText(qint64 Bytes) { return QLocale().formattedDataSize(Bytes, Bytes < 1024 ? 0 : Bytes >= 1024LL * 1024 * 1024 ? 2 : 1, QLocale::DataSizeTraditionalFormat).replace(QStringLiteral("kB"), QStringLiteral("KB")); }
        void Dress(QTableWidget* Table)
        {
            DressTable(Table); Table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        }
        QTableWidgetItem* Cell(QTableWidget* Table, int Row, int Column, const QString& Text, std::optional<QColor> Colour = {})
        {
            auto* Out = Table->item(Row, Column); if (!Out) { Out = new QTableWidgetItem; Table->setItem(Row, Column, Out); }
            if (Out->text() != Text) { Out->setText(Text); Out->setToolTip(Text); }
            Out->setForeground(Colour ? QBrush(*Colour) : QBrush()); return Out;
        }
        // The band with the buttons at the bottom of a window.
        std::pair<ComicBand*, QHBoxLayout*> Footer()
        {
            auto* Band = new ComicBand(Token::Foot, ComicBand::Edge::Top); Band->setFixedHeight(65);
            auto* Line = new QHBoxLayout(Band); Line->setContentsMargins(16, 17, 16, 16); Line->setSpacing(8); return {Band, Line};
        }
        Button* Tall(const QString& Text, const char* Id) { auto* Out = new Button(Text); Out->setObjectName(Id); Out->setMinimumHeight(32); Out->setAutoDefault(false); return Out; }
        void FitScreen(QDialog* Dialog, QSize Wanted, QSize Least)
        {
            const auto Room = (Dialog->parentWidget() ? Dialog->parentWidget()->screen() : Dialog->screen())->availableGeometry().size();
            Dialog->resize(Wanted.boundedTo(Room * .92)); Dialog->setMinimumSize(Least.boundedTo(Room));
        }
    }

    class WorkList::Model final : public QAbstractListModel
    {
    public:
        explicit Model(WorkList* List) : QAbstractListModel(List), list_(List) {}
        int rowCount(const QModelIndex& Parent = {}) const override { return Parent.isValid() ? 0 : int(rows_.size()); }
        Qt::ItemFlags flags(const QModelIndex& Index) const override { return QAbstractListModel::flags(Index) | Qt::ItemIsUserCheckable; }
        QVariant data(const QModelIndex& Index, int Role) const override
        {
            if (!Index.isValid() || Index.row() >= rows_.size()) return {};
            auto* Batch = list_->Batch(); const int Work = rows_[Index.row()]; if (Work >= Batch->Count()) return {};
            if (Role == WorkRole) return Work;
            if (Role == Qt::CheckStateRole) return Batch->At(Work).picked_ ? Qt::Checked : Qt::Unchecked;
            const auto& Title = Batch->At(Work).files_.title_;
            if (Role == Qt::DisplayRole || Role == Qt::AccessibleTextRole) return (Title.isEmpty() ? QFileInfo(Batch->At(Work).files_.files_.value(0)).completeBaseName() : Title) + QStringLiteral(", ") + Batch->Detail(Work) + QStringLiteral(", ") + Batch->State(Work);
            if (Role == Qt::ToolTipRole) return Batch->At(Work).files_.files_.size() == 1 ? QDir::toNativeSeparators(Batch->At(Work).files_.files_.first()) : tr("파일 %1개").arg(Batch->At(Work).files_.files_.size());
            return {};
        }
        bool setData(const QModelIndex& Index, const QVariant& Value, int Role) override
        {
            if (Role != Qt::CheckStateRole || !Index.isValid()) return false;
            const int Work = rows_[Index.row()]; const bool On = Value.toInt() == Qt::Checked; if (On && !list_->Batch()->At(Work).finder_->Work()) return false;
            list_->Batch()->Pick(Work, On); return true;
        }
        void Set(QList<int> Rows) { if (rows_ == Rows) return; beginResetModel(); rows_ = std::move(Rows); endResetModel(); }
        void Tell(int Work) { if (const int Row = int(rows_.indexOf(Work)); Row >= 0) emit dataChanged(index(Row), index(Row)); }
        const QList<int>& Rows() const { return rows_; }
    private:
        WorkList* list_;
        QList<int> rows_;
    };

    namespace
    {
        class WorkPainter final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {100, WorkHeight}; }
            static QRect Box(const QRect& Row) { return {Row.left() + 16, Row.center().y() - 7, 16, 16}; }
            void paint(QPainter* Paint, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                const auto* List = static_cast<const WorkList*>(parent()); auto* Batch = List->Batch(); const int At = Index.data(WorkRole).toInt(); if (At >= Batch->Count()) return;
                const auto& Work = Batch->At(At); const bool On = Option.state & QStyle::State_Selected, Square = fm::style::squareCorners(fm::style::themeColorsFor(List)); const auto Accent = Shade(List, Token::Accent);
                Paint->save(); Paint->setRenderHint(QPainter::Antialiasing); const auto Box = QRectF(Option.rect);
                if (On) { Paint->setPen(QPen(Accent, 2)); Paint->setBrush(Shade(List, Token::AccentSoft)); Paint->drawRect(Box.adjusted(1, 1, -1, -1)); }
                QStyleOptionViewItem Check(Option); Check.rect = WorkPainter::Box(Option.rect); Check.state &= ~(QStyle::State_HasFocus | QStyle::State_Selected | QStyle::State_On | QStyle::State_Off);
                Check.state |= Work.picked_ ? QStyle::State_On : QStyle::State_Off; if (!Work.finder_->Work()) Check.state &= ~QStyle::State_Enabled;
                List->style()->drawPrimitive(QStyle::PE_IndicatorItemViewItemCheck, &Check, Paint, List);

                const QRectF Place(Box.left() + 40, Box.top() + (WorkHeight - 57) / 2., 40, 57); QPainterPath Clip; Clip.addRoundedRect(Place, Square ? 0 : 2, Square ? 0 : 2);
                const auto* Found = Work.finder_->Work(); if (!Found && !Work.finder_->Works().isEmpty()) { static thread_local FoundWork First; First = Work.finder_->Works().first(); Found = &First; }
                if (const auto Picture = Found ? Work.finder_->Cover(*Found) : QPixmap{}; !Picture.isNull()) {
                    Paint->save(); Paint->setClipPath(Clip); Paint->setRenderHint(QPainter::SmoothPixmapTransform);
                    const auto Fit = QSizeF(Picture.size()).scaled(Place.size(), Qt::KeepAspectRatioByExpanding); Paint->drawPixmap(QRectF(Place.center() - QPointF(Fit.width() / 2, Fit.height() / 2), Fit), Picture, QRectF(Picture.rect())); Paint->restore();
                } else { Paint->fillPath(Clip, Shade(List, Token::Foot)); fm::style::glyphIcon(fm::style::Glyph::Image, Shade(List, Token::Fg3), 16).paint(Paint, QRectF(Place.center() - QPointF(8, 8), QSizeF(16, 16)).toRect()); }

                auto Bold = Option.font, Little = Option.font; Bold.setBold(true); Little.setPixelSize(12); const QFontMetricsF Large(Bold), Plain(Option.font), Tiny(Little); const qreal Left = Box.left() + 88, Right = Box.right() - 16;
                qreal Y = Box.top() + (WorkHeight - Large.height() - Tiny.height() - Plain.height() - 4) / 2;
                const auto Text = [&](const QFont& Font, const QFontMetricsF& Size, Token Colour, qreal X, const QString& What) { Paint->setFont(Font); Paint->setPen(Shade(List, Colour)); Paint->drawText(QRectF(X, Y, Right - X, Size.height()), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, Size.elidedText(What, Qt::ElideRight, Right - X)); Y += Size.height() + 2; };
                Text(Bold, Large, Token::Fg, Left, Work.files_.title_.isEmpty() ? QFileInfo(Work.files_.files_.value(0)).completeBaseName() : Work.files_.title_); Text(Little, Tiny, Token::Fg2, Left, Batch->Detail(At));
                // The sign repeats the words beside it.
                const auto Verdict = Batch->Of(At); const auto Icon = Verdict == ComicBatch::Verdict::Certain ? fm::style::Glyph::CheckCircle : Verdict == ComicBatch::Verdict::Check ? fm::style::Glyph::Warning : fm::style::Glyph::Info;
                fm::style::glyphIcon(Icon, Shade(List, Verdict == ComicBatch::Verdict::Certain ? Token::Ok : Verdict == ComicBatch::Verdict::Check ? Token::Warn : Token::Fg3), 16).paint(Paint, QRect(int(Left), int(Y + (Plain.height() - 16) / 2), 16, 16));
                Text(Option.font, Plain, Token::Fg, Left + 24, Batch->State(At));
                if (!On && Index.row() + 1 < Index.model()->rowCount()) { Paint->setPen(Shade(List, Token::Line)); Paint->drawLine(QPointF(Box.left(), Box.bottom() - .5), QPointF(Box.right(), Box.bottom() - .5)); }
                Paint->restore();
            }
            bool editorEvent(QEvent* Event, QAbstractItemModel* Model, const QStyleOptionViewItem& Option, const QModelIndex& Index) override
            {
                const bool Key = Event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Space;
                const bool Click = Event->type() == QEvent::MouseButtonRelease && Box(Option.rect).adjusted(-8, -8, 8, 8).contains(static_cast<QMouseEvent*>(Event)->position().toPoint());
                return (Key || Click) && Model->setData(Index, Index.data(Qt::CheckStateRole).toInt() == Qt::Checked ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
            }
        };
    }

    WorkList::WorkList(ComicBatch* Batch, QWidget* Parent) : QListView(Parent), batch_(Batch)
    {
        setObjectName("comicWorks"); setAccessibleName(tr("작품")); model_ = new Model(this); setModel(model_); setItemDelegate(new WorkPainter(this)); setUniformItemSizes(true); setFrameShape(NoFrame); setVerticalScrollMode(ScrollPerPixel); setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        connect(selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { emit currentWork(Current()); });
    }
    bool WorkList::fits(int Work, Filter Which) const { return Which == Filter::All || (batch_->Of(Work) == ComicBatch::Verdict::Certain) == (Which == Filter::Certain); }
    int WorkList::CountOf(Filter Which) const { int Out = 0; for (int I = 0; I < batch_->Count(); ++I) Out += fits(I, Which); return Out; }
    int WorkList::Current() const { const auto Now = currentIndex(); return Now.isValid() && Now.row() < model_->Rows().size() ? model_->Rows()[Now.row()] : -1; }
    void WorkList::Select(int Work) { if (const int Row = int(model_->Rows().indexOf(Work)); Row >= 0) { setCurrentIndex(model_->index(Row)); scrollTo(model_->index(Row)); } }
    void WorkList::Show(Filter Which) { filter_ = Which; Refresh(); }
    void WorkList::Refresh()
    {
        // The work the user looks at stays, also when it changes its group.
        const int Now = Current(); QList<int> Rows; for (int I = 0; I < batch_->Count(); ++I) if (I == Now || fits(I, filter_)) Rows << I;
        const bool Same = Rows == model_->Rows(); model_->Set(Rows); if (Same) { viewport()->update(); return; }
        if (Rows.isEmpty()) { emit currentWork(-1); return; }
        Select(Rows.contains(Now) ? Now : Rows.first());
    }
    void WorkList::Refresh(int Work) { model_->Tell(Work); }

    ComicBatchWindow::ComicBatchWindow(ComicHost* Host, ComicSettings Settings, const QStringList& Paths, QWidget* Parent) : QDialog(Parent), host_(Host)
    {
        setObjectName("comicBatch"); setWindowTitle(tr("만화 정보 찾기")); setWindowFlags(windowFlags() | Qt::WindowMinMaxButtonsHint); FitScreen(this, {1440, 868}, {860, 520});
        batch_ = new ComicBatch(Host, std::move(Settings), this);
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0);
        auto* Top = new ComicBand(Token::Surface, ComicBand::Edge::Bottom); Top->setFixedHeight(76); auto* Line = new QHBoxLayout(Top); Line->setContentsMargins(16, 0, 16, 1); Line->setSpacing(8);
        auto* Names = new QVBoxLayout; Names->setSpacing(0); Names->addStretch(); path_ = new Label({}, Label::Heading); path_->setObjectName("comicPath"); path_->setElideMode(Qt::ElideMiddle); found_ = new Label({}, Label::Body); found_->setTone(Label::Secondary); found_->setObjectName("comicFound"); Names->addWidget(path_); Names->addWidget(found_); Names->addStretch(); Line->addLayout(Names, 1);
        auto* Rules = Tall(tr("이름 규칙"), "comicRulesOfAll"); Rules->setToolTip(tr("파일 이름에서 작품을 알아내는 규칙을 바꿉니다.")); connect(Rules, &Button::clicked, this, &ComicBatchWindow::rulesRequested); Line->addWidget(Rules);
        regroup_ = Tall(tr("다시 묶기"), "comicRegroup"); regroup_->setGlyph(glyph::Refresh); regroup_->setToolTip(tr("폴더와 파일 이름을 다시 읽습니다. 확정한 작품은 그대로 둡니다.")); Line->addWidget(regroup_); Root->addWidget(Top);

        auto* Body = new QHBoxLayout; Body->setContentsMargins(0, 0, 0, 0); Body->setSpacing(0); Root->addLayout(Body, 1);
        auto* Left = new ComicBand(Token::Surface, ComicBand::Edge::None); Left->setFixedWidth(ListWidth); auto* Side = new QVBoxLayout(Left); Side->setContentsMargins(0, 0, 0, 0); Side->setSpacing(0);
        auto* Head = new ComicBand(Token::Surface, ComicBand::Edge::Bottom); Head->setFixedHeight(41); auto* HeadLine = new QHBoxLayout(Head); HeadLine->setContentsMargins(16, 0, 16, 1);
        filter_ = new SegmentedControl({tr("전체"), tr("확실"), tr("확인")}); filter_->setObjectName("comicFilter"); filter_->setSegmentSize(SegmentedControl::Compact); filter_->setSingleTabStop(true); filter_->setCurrentIndex(0); filter_->setAccessibleName(tr("작품 거르기")); HeadLine->addWidget(filter_); HeadLine->addStretch();
        works_ = new WorkList(batch_); Side->addWidget(Head); Side->addWidget(works_, 1); Body->addWidget(Left);
        auto* Edge = new ComicBand(Token::Line, ComicBand::Edge::None); Edge->setFixedWidth(1); Body->addWidget(Edge);
        scroll_ = new QScrollArea; scroll_->setObjectName("comicWork"); scroll_->setWidgetResizable(true); scroll_->setFrameShape(QFrame::NoFrame); scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); Body->addWidget(scroll_, 1);

        auto [Band, Foot] = Footer(); summary_ = new Label({}, Label::Body); summary_->setObjectName("comicSummary"); summary_->setElideMode(Qt::ElideRight); Foot->addWidget(summary_, 1);
        close_ = Tall(tr("닫기"), "comicClose"); confirm_ = Tall(tr("이 후보로 확정"), "comicConfirm"); save_ = Tall(tr("저장 내용 확인…"), "comicPlan"); save_->setRole(Button::Primary); Foot->addWidget(close_); Foot->addWidget(confirm_); Foot->addWidget(save_); Root->addWidget(Band);

        connect(filter_, &SegmentedControl::currentIndexChanged, this, [this](int At) { works_->Show(WorkList::Filter(At)); });
        connect(works_, &WorkList::currentWork, this, &ComicBatchWindow::showWork); connect(regroup_, &Button::clicked, batch_, &ComicBatch::Regroup); connect(close_, &Button::clicked, this, &QDialog::close);
        connect(confirm_, &Button::clicked, this, &ComicBatchWindow::confirm); connect(save_, &Button::clicked, this, &ComicBatchWindow::plan);
        connect(batch_, &ComicBatch::reset, this, [this] {
            works_->Refresh(); showWork(works_->Current()); refresh();
        });
        connect(batch_, &ComicBatch::browserRequested, this, &ComicBatchWindow::browserRequested);
        connect(batch_, &ComicBatch::scanned, this, &ComicBatchWindow::refresh);
        connect(batch_, &ComicBatch::changed, this, [this](int Work) { works_->Refresh(Work); works_->Refresh(); refresh(); });
        path_->setText(QDir::toNativeSeparators(Paths.size() == 1 ? Paths.first() : QFileInfo(Paths.value(0)).absolutePath())); batch_->Open(Paths); refresh(); works_->setFocus();
    }
    void ComicBatchWindow::showWork(int Work)
    {
        auto* Session = Work >= 0 && Work < batch_->Count() ? batch_->At(Work).session_.get() : nullptr;
        if (Session == shown_ && (pane_ || !Session)) { refresh(); return; }
        shown_ = Session; if (auto* Old = scroll_->takeWidget()) Old->deleteLater();
        if (Session) {
            pane_ = new MatchTab(Session, batch_->At(Work).finder_); pane_->SetWhole(true); scroll_->setWidget(pane_);
            connect(pane_, &MatchTab::settingsRequested, this, &ComicBatchWindow::settingsRequested);
            connect(pane_, &MatchTab::renamed, this, [this, Session](const QString& Title, const QString& Author) { for (int I = 0; I < batch_->Count(); ++I) if (batch_->At(I).session_.get() == Session) { batch_->Rename(I, Title, Author); return; } });
        }
        refresh();
    }
    void ComicBatchWindow::refresh()
    {
        const int Count = batch_->Count(); found_->setText(batch_->Scanning() ? tr("만화 파일을 찾는 중… %1개").arg(batch_->Scanned()) : Count ? tr("만화 파일 %1개를 작품 %2개로 묶었습니다").arg(batch_->Files()).arg(Count) : tr("이 위치에는 만화 파일이 없습니다"));
        const QStringList Items{tr("전체 %1").arg(Count), tr("확실 %1").arg(works_->CountOf(WorkList::Filter::Certain)), tr("확인 %1").arg(works_->CountOf(WorkList::Filter::Check))};
        if (filter_->items() != Items) for (int I = 0; I < 3; ++I) if (auto* One = filter_->button(I)) One->setText(Items[I]);
        const auto Picked = batch_->Picked(); int Files = 0; for (const int I : Picked) Files += int(batch_->At(I).files_.files_.size());
        summary_->setText(Picked.isEmpty() ? tr("저장할 작품이 없습니다. 확인이 필요한 작품은 후보를 고르고 확정하세요.") : tr("저장할 작품 %1개 · 파일 %2개. 확인이 필요한 작품은 저장하지 않습니다.").arg(Picked.size()).arg(Files));
        regroup_->setEnabled(!batch_->Scanning()); save_->setEnabled(!Picked.isEmpty() && std::ranges::none_of(Picked, [this](int I) { return batch_->At(I).session_->Saving(); }));
        const int Now = works_->Current(); confirm_->setEnabled(Now >= 0 && Now < Count && batch_->At(Now).finder_->Work() && !batch_->At(Now).confirmed_ && batch_->At(Now).finder_->Now() == ComicFinder::State::Found);
    }
    MatchTab* ComicBatchWindow::Pane() const { return pane_; }
    bool ComicBatchWindow::RequestClose()
    {
        const int Count = batch_->Unsaved(); if (!Count) return true;
        return hc::ui::MessageDialog::question(this, windowTitle(), tr("확정한 작품 %1개를 저장하지 않았습니다. 저장하지 않고 닫으시겠습니까?").arg(Count), QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
    }
    void ComicBatchWindow::reject() { if (RequestClose()) QDialog::reject(); }
    void ComicBatchWindow::confirm()
    {
        const int Now = works_->Current(); if (Now < 0 || !batch_->Confirm(Now)) return;
        // On to the next one which needs a look.
        for (int Step = 1; Step < batch_->Count(); ++Step) if (const int Next = (Now + Step) % batch_->Count(); batch_->Of(Next) == ComicBatch::Verdict::Check) { works_->Select(Next); return; }
    }
    void ComicBatchWindow::plan()
    {
        ComicPlanDialog Ask(batch_, this); if (Ask.exec() != Accepted) return;
        emit saveRequested(Ask.Rows());
    }

    // The names of the files keep their room in a small window.
    void ComicPlanDialog::resizeEvent(QResizeEvent* Event)
    {
        QDialog::resizeEvent(Event); const int Wide = width() - 32;
        table_->setColumnWidth(1, qBound(120, Wide * 21 / 100, 208)); table_->setColumnWidth(2, qBound(80, Wide * 16 / 100, 160)); table_->setColumnWidth(3, qBound(120, Wide * 15 / 100, 144));
    }
    ComicPlanDialog::ComicPlanDialog(ComicBatch* Batch, QWidget* Parent) : QDialog(Parent), batch_(Batch)
    {
        setObjectName("comicPlanDialog"); setWindowTitle(tr("저장 내용 확인")); setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint); FitScreen(this, {1040, 728}, {760, 480});
        // Nothing is asked in the middle of a save with many files.
        if (batch_->Settings().rar_ == ComicSettings::RarPolicy::Ask) batch_->Adjust([](ComicSettings& Now) { Now.rar_ = ComicSettings::RarPolicy::Convert; });
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0); auto* Body = new QVBoxLayout; Body->setContentsMargins(16, 16, 16, 16); Body->setSpacing(16); Root->addLayout(Body, 1);
        auto* Top = new QHBoxLayout; filter_ = new SegmentedControl({tr("전체"), tr("새로 넣기"), tr("채우기"), tr("CBZ로 바꾸기"), tr("건너뜀")}); filter_->setObjectName("comicPlanFilter"); filter_->setSegmentSize(SegmentedControl::Compact); filter_->setSingleTabStop(true); filter_->setCurrentIndex(0); filter_->setAccessibleName(tr("파일 거르기"));
        detail_ = new Button(tr("바뀌는 값 보기")); detail_->setObjectName("comicPlanValues"); detail_->setCompact(true); detail_->setCheckable(true); detail_->setAutoDefault(false); Top->addWidget(filter_); Top->addStretch(); Top->addWidget(detail_); Body->addLayout(Top);
        table_ = new QTableWidget; table_->setObjectName("comicPlanTable"); table_->setAccessibleName(tr("저장할 파일")); table_->setColumnCount(4); table_->setHorizontalHeaderLabels({tr("파일"), tr("하는 일"), tr("항목"), tr("다시 쓰는 크기")}); Dress(table_);
        auto* Head = table_->horizontalHeader(); Head->setSectionResizeMode(QHeaderView::Fixed); Head->setSectionResizeMode(0, QHeaderView::Stretch); table_->setColumnWidth(1, 208); table_->setColumnWidth(2, 160); table_->setColumnWidth(3, 144); table_->horizontalHeaderItem(3)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter); Body->addWidget(table_, 3);
        values_ = new QTableWidget; values_->setObjectName("comicPlanDetail"); values_->setAccessibleName(tr("바뀌는 값")); values_->setColumnCount(3); values_->setHorizontalHeaderLabels({tr("항목"), tr("지금 값"), tr("새 값")}); Dress(values_); values_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); values_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed); values_->setColumnWidth(0, 152); values_->hide(); Body->addWidget(values_, 2);

        auto* Card = new fm::ui::Card; Card->setObjectName("comicPlanOptions"); auto* Grid = new QGridLayout(Card); Grid->setContentsMargins(16, 16, 16, 16); Grid->setHorizontalSpacing(16); Grid->setVerticalSpacing(8); Grid->setColumnMinimumWidth(0, 136); Grid->setColumnStretch(2, 1);
        const auto Row = [&](const QString& Name, QWidget* Input, const QString& Hint) { const int At = Grid->rowCount(); auto* Text = new Label(Name, Label::Body); auto* Help = new Label(Hint, Label::Meta); Help->setWordWrap(true); if (qobject_cast<QComboBox*>(Input)) Input->setFixedWidth(248); Input->setMinimumHeight(32); Input->setAccessibleName(Name); Input->setAccessibleDescription(Hint); Grid->addWidget(Text, At, 0); Grid->addWidget(Input, At, 1); Grid->addWidget(Help, At, 2); };
        existing_ = new QComboBox; existing_->setObjectName("comicPlanExisting"); existing_->addItems({tr("빈 항목만 채우기"), tr("새 값으로 바꾸기"), tr("건너뛰기")}); existing_->setCurrentIndex(int(batch_->Settings().existing_)); Row(tr("이미 있는 정보"), existing_, tr("HC가 모르는 요소도 그대로 둡니다."));
        rar_ = new QComboBox; rar_->setObjectName("comicPlanRar"); rar_->addItems({tr("CBZ로 바꾸고 원본 유지"), tr("XML만 따로 저장")}); rar_->setCurrentIndex(batch_->Settings().rar_ == ComicSettings::RarPolicy::Sidecar); Row(QStringLiteral("CBR · RAR"), rar_, tr("새 CBZ를 확인한 뒤에도 원본 CBR을 지우지 않습니다."));
        cover_ = new QComboBox; cover_->setObjectName("comicPlanCover"); cover_->addItems({tr("넣지 않음"), tr("맨 앞에 넣기")}); cover_->setCurrentIndex(batch_->Settings().cover_); Row(tr("표지 그림"), cover_, tr("넣으면 찾은 표지가 맨 앞에 새 쪽으로 들어갑니다."));
        time_ = new QCheckBox(tr("바꾸지 않기")); time_->setObjectName("comicPlanTime"); time_->setChecked(batch_->Settings().keepTime_); Row(tr("파일 수정 시각"), time_, tr("켜면 Komga, Kavita가 바뀐 파일을 알아채지 못할 수 있습니다.")); Body->addWidget(Card);
        auto [Band, Foot] = Footer(); total_ = new Label({}, Label::Body); total_->setObjectName("comicPlanTotal"); total_->setElideMode(Qt::ElideRight); auto* Cancel = Tall(tr("취소"), "comicPlanCancel"); save_ = Tall({}, "comicPlanSave"); save_->setRole(Button::Primary); save_->setDefault(true); Foot->addWidget(total_, 1); Foot->addWidget(Cancel); Foot->addWidget(save_); Root->addWidget(Band);

        const auto Change = [this](auto Apply) { batch_->Adjust(Apply); refresh(); };
        connect(existing_, &QComboBox::activated, this, [Change](int At) { Change([At](ComicSettings& Now) { Now.existing_ = ComicSettings::Existing(At); }); });
        connect(rar_, &QComboBox::activated, this, [Change](int At) { Change([At](ComicSettings& Now) { Now.rar_ = At ? ComicSettings::RarPolicy::Sidecar : ComicSettings::RarPolicy::Convert; }); });
        connect(cover_, &QComboBox::activated, this, [Change](int At) { Change([At](ComicSettings& Now) { Now.cover_ = At == 1; }); });
        connect(time_, &QCheckBox::toggled, this, [Change](bool On) { Change([On](ComicSettings& Now) { Now.keepTime_ = On; }); });
        connect(filter_, &SegmentedControl::currentIndexChanged, this, &ComicPlanDialog::fill); connect(detail_, &Button::toggled, this, [this](bool On) { values_->setVisible(On); values(); });
        connect(table_, &QTableWidget::currentCellChanged, this, &ComicPlanDialog::values);
        connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* Item) {
            if (filling_ || Item->column()) return; auto& Row = rows_[shown_[Item->row()]]; if (Row.what_ == SaveRow::What::Skip) return;
            Row.picked_ = Item->checkState() == Qt::Checked; if (Row.picked_) off_.remove(Row.path_); else off_.insert(Row.path_); totals(); });
        connect(Cancel, &Button::clicked, this, &QDialog::reject); connect(save_, &Button::clicked, this, &QDialog::accept);
        // Covers arrive one by one.
        wait_.setInterval(200); connect(&wait_, &QTimer::timeout, this, [this] { if (batch_->Loading()) totals(); else { wait_.stop(); refresh(); } });
        refresh(); if (table_->rowCount()) table_->setCurrentCell(0, 0);
    }
    void ComicPlanDialog::refresh()
    {
        rows_ = PlanRows(*batch_); for (auto& Row : rows_) if (off_.contains(Row.path_)) Row.picked_ = false;
        using What = SaveRow::What; const auto Count = [&](std::initializer_list<What> Kinds) { return int(std::ranges::count_if(rows_, [&](const SaveRow& Row) { return std::ranges::find(Kinds, Row.what_) != Kinds.end(); })); };
        const QStringList Names{tr("전체 %1").arg(rows_.size()), tr("새로 넣기 %1").arg(Count({What::New})), tr("채우기 %1").arg(Count({What::Fill, What::Replace})), (batch_->Settings().rar_ == ComicSettings::RarPolicy::Sidecar ? tr("XML 따로 %1") : tr("CBZ로 바꾸기 %1")).arg(Count({What::Convert, What::Beside})), tr("건너뜀 %1").arg(Count({What::Skip}))};
        for (int I = 0; I < Names.size(); ++I) if (auto* One = filter_->button(I)) One->setText(Names[I]);
        fill(); if (batch_->Loading()) wait_.start();
    }
    void ComicPlanDialog::fill()
    {
        const QScopedValueRollback<bool> Guard(filling_, true); using What = SaveRow::What; const int Which = filter_->currentIndex(); shown_.clear(); static const QFileIconProvider Icons;
        for (int I = 0; I < rows_.size(); ++I) { const auto Kind = rows_[I].what_; if (!Which || (Which == 1 && Kind == What::New) || (Which == 2 && (Kind == What::Fill || Kind == What::Replace)) || (Which == 3 && (Kind == What::Convert || Kind == What::Beside)) || (Which == 4 && Kind == What::Skip)) shown_ << I; }
        table_->setRowCount(int(shown_.size())); const auto Muted = Shade(this, Token::Fg3);
        for (int I = 0; I < shown_.size(); ++I) {
            const auto& Row = rows_[shown_[I]]; const bool Skip = Row.what_ == What::Skip; const auto Colour = Skip ? std::optional(Muted) : std::nullopt;
            auto* First = Cell(table_, I, 0, QFileInfo(Row.path_).fileName(), Colour); First->setIcon(Icons.icon(QFileInfo(Row.path_))); First->setToolTip(QDir::toNativeSeparators(Row.path_));
            First->setFlags(Skip ? Qt::ItemIsSelectable | Qt::ItemIsEnabled : Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsUserCheckable); First->setCheckState(Row.Wanted() ? Qt::Checked : Qt::Unchecked);
            Cell(table_, I, 1, WhatText(Row.what_), Colour); Cell(table_, I, 2, Skip ? Row.reason_ : tr("%1개").arg(Row.count_), Colour); Cell(table_, I, 3, SizeText(Row.size_), Colour)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        }
        totals(); values();
    }
    void ComicPlanDialog::values()
    {
        if (!values_->isVisibleTo(this)) return;
        const int At = table_->currentRow(); values_->setRowCount(0); if (At < 0 || At >= shown_.size()) return;
        const auto& Row = rows_[shown_[At]];
        for (int I = 0; I <= int(Key::Rating); ++I) {
            const auto Now = Row.session_->ViewOne(Row.path_, Key(I)); if (!Now.changed_) continue;
            const int Line = values_->rowCount(); values_->insertRow(Line); Cell(values_, Line, 0, Caption(Key(I))); Cell(values_, Line, 1, Now.before_.isEmpty() ? tr("없음") : Now.before_.simplified(), Now.before_.isEmpty() ? std::optional(Shade(this, Token::Fg3)) : std::nullopt); Cell(values_, Line, 2, Now.text_.simplified());
        }
    }
    void ComicPlanDialog::totals()
    {
        int Files = 0; qint64 Bytes = 0; for (const auto& Row : rows_) if (Row.Wanted()) { ++Files; Bytes += Row.size_; }
        const int Loading = batch_->Loading();
        total_->setText(Loading ? tr("표지를 받는 중… %1개 남음").arg(Loading) : Files ? tr("파일 %1개 · 다시 쓰는 양 %2 · 필요한 여유 공간 약 %3").arg(Files).arg(SizeText(Bytes), SizeText(NeededSpace(rows_))) : tr("저장할 파일이 없습니다"));
        save_->setText(tr("%1개에 저장").arg(Files)); save_->setEnabled(Files && !Loading);
    }

    ComicRunDialog::ComicRunDialog(ComicSaveRun* Run, QWidget* Parent) : QDialog(Parent), run_(Run)
    {
        setObjectName("comicRun"); setWindowTitle(tr("만화 정보 저장")); setWindowFlags(windowFlags() | Qt::WindowMaximizeButtonHint); FitScreen(this, {760, 488}, {560, 360}); run_->setParent(this);
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(0, 0, 0, 0); Root->setSpacing(0); auto* Body = new QVBoxLayout; Body->setContentsMargins(16, 16, 16, 16); Body->setSpacing(8); Root->addLayout(Body, 1);
        auto* Top = new QHBoxLayout; head_ = new Label({}, Label::Heading); head_->setObjectName("comicRunHead"); head_->setElideMode(Qt::ElideMiddle); position_ = new Label({}, Label::Body); position_->setTabularNumbers(true); Top->addWidget(head_, 1); Top->addWidget(position_); Body->addLayout(Top);
        bar_ = new ProgressBar; bar_->setTextVisible(false); bar_->setRange(0, 1000); bar_->setAccessibleName(tr("저장 진행")); Body->addWidget(bar_); text_ = new Label({}, Label::Description); text_->setObjectName("comicRunText"); Body->addWidget(text_); Body->addSpacing(8);
        table_ = new QTableWidget; table_->setObjectName("comicRunTable"); table_->setAccessibleName(tr("파일별 결과")); table_->setColumnCount(2); Dress(table_); table_->horizontalHeader()->hide(); table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed); table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch); table_->setColumnWidth(1, 296); Body->addWidget(table_, 1);
        hint_ = new Label(tr("되돌리면 이전 ComicInfo.xml을 다시 넣고, 새로 넣은 파일에서는 뺍니다. 넣은 표지도 뺍니다. CBR에서 바꾼 CBZ는 휴지통으로 보냅니다."), Label::Meta); hint_->setWordWrap(true); Body->addSpacing(8); Body->addWidget(hint_);
        auto [Band, Foot] = Footer(); undo_ = Tall(tr("되돌리기…"), "comicRunUndo"); away_ = Tall(tr("백그라운드로"), "comicRunAway"); stop_ = Tall(tr("중지"), "comicRunStop"); again_ = Tall({}, "comicRunAgain"); close_ = Tall(tr("닫기"), "comicRunClose"); close_->setRole(Button::Primary); Foot->addWidget(undo_); Foot->addStretch(); Foot->addWidget(away_); Foot->addWidget(stop_); Foot->addWidget(again_); Foot->addWidget(close_); Root->addWidget(Band);
        connect(away_, &Button::clicked, this, &QWidget::hide); connect(stop_, &Button::clicked, this, [this] { stop_->setEnabled(false); run_->Stop(); }); connect(again_, &Button::clicked, run_, &ComicSaveRun::Start); connect(close_, &Button::clicked, this, &QDialog::accept);
        connect(undo_, &Button::clicked, this, [this] {
            const auto Go = hc::ui::MessageDialog::question(this, tr("만화 정보 저장"), tr("저장한 파일 %1개를 저장하기 전으로 되돌리시겠습니까?").arg(run_->Done()) + QStringLiteral("\n\n") + hint_->text(), QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
            if (Go == QMessageBox::Yes) run_->Undo(); });
        connect(run_, &ComicSaveRun::changed, this, &ComicRunDialog::refresh); connect(run_, &ComicSaveRun::finished, this, [this] { stop_->setEnabled(true); fill(); refresh(); });
        fill(); refresh();
    }
    void ComicRunDialog::reject() { if (run_->Running()) hide(); else QDialog::reject(); }
    QString ComicRunDialog::Headline() const
    {
        const int Done = run_->Done(), Failed = run_->Failed(), Left = run_->Left(); const auto Undone = std::ranges::count(run_->Rows(), SaveRow::State::Undone, &SaveRow::state_);
        QStringList Out; if (Undone) Out << tr("%1개 되돌림").arg(Undone); if (Done || !Undone) Out << tr("%1개 저장").arg(Done); if (Failed) Out << tr("%1개 저장하지 못함").arg(Failed); if (Left) Out << tr("%1개 남음").arg(Left);
        return Out.join(QStringLiteral(", "));
    }
    void ComicRunDialog::fill()
    {
        // What needs a look comes first once the save is over.
        order_.clear(); const auto& Rows = run_->Rows(); for (int I = 0; I < Rows.size(); ++I) order_ << I;
        if (!run_->Running()) std::ranges::stable_sort(order_, [&](int A, int B) { return Rows[A].state_ == SaveRow::State::Failed && Rows[B].state_ != SaveRow::State::Failed; });
        table_->setRowCount(int(Rows.size()));
    }
    void ComicRunDialog::refresh()
    {
        const auto& Rows = run_->Rows(); const bool Running = run_->Running();
        for (int I = 0; I < order_.size(); ++I) {
            const auto& Row = Rows[order_[I]]; using Is = SaveRow::State; const auto Icon = Row.state_ == Is::Done ? fm::style::Glyph::CheckCircle : Row.state_ == Is::Failed ? fm::style::Glyph::Warning : Row.state_ == Is::Undone ? fm::style::Glyph::Undo : fm::style::Glyph::ChevronRight;
            auto* Name = Cell(table_, I, 0, QFileInfo(Row.what_ == SaveRow::What::Convert && Row.state_ == Is::Done ? ConvertedPath(Row.path_) : Row.path_).fileName()); const auto Text = StateText(Row);
            if (Name->data(Qt::UserRole) != QVariant(int(Row.state_))) { Name->setData(Qt::UserRole, int(Row.state_)); Name->setIcon(Row.state_ == Is::Waiting || Row.state_ == Is::Passed ? DashIcon(Shade(this, Token::Fg3)) : fm::style::glyphIcon(Icon, Shade(this, Row.state_ == Is::Done ? Token::Ok : Row.state_ == Is::Failed ? Token::Danger : Row.state_ == Is::Saving ? Token::Accent : Token::Fg3), 16)); if (Row.state_ == Is::Saving) table_->scrollToItem(Name); }
            auto* State = Cell(table_, I, 1, Text, Shade(this, Row.state_ == Is::Waiting ? Token::Fg3 : Token::Fg2)); const auto Back = Row.state_ == Is::Saving ? QBrush(Shade(this, Token::AccentSoft)) : QBrush{};
            if (Row.state_ == Is::Failed && Row.error_) State->setToolTip(ErrorLine(*Row.error_));
            if (Name->background() != Back) { Name->setBackground(Back); State->setBackground(Back); }
        }
        bar_->setVisible(Running); position_->setVisible(Running); hint_->setVisible(!Running && run_->CanUndo()); away_->setVisible(Running); stop_->setVisible(Running); close_->setVisible(!Running); undo_->setVisible(!Running && run_->CanUndo());
        const int Rest = run_->Failed() + run_->Left(); again_->setVisible(!Running && Rest); again_->setText(run_->Failed() ? tr("%1개 다시 시도").arg(Rest) : tr("%1개 이어서 저장").arg(Rest));
        if (Running) {
            const auto Saving = std::ranges::find(Rows, SaveRow::State::Saving, &SaveRow::state_);
            head_->setText((run_->Undoing() ? tr("되돌리는 중") : Saving == Rows.end() ? tr("준비하는 중") : StateText(*Saving)) + (run_->Current().isEmpty() ? QString{} : QStringLiteral(" · ") + run_->Current())); position_->setText(tr("%1 / %2").arg(run_->Position() + 1).arg(run_->Total()));
            bar_->setValue(run_->BytesTotal() ? int(1000. * double(run_->BytesDone()) / double(run_->BytesTotal())) : run_->Total() ? 1000 * run_->Position() / run_->Total() : 0);
            text_->setText(run_->Undoing() ? tr("이전 정보를 다시 넣습니다.") : tr("%1 / %2 · 새 압축 파일을 확인한 뒤 원본과 바꿉니다").arg(SizeText(qint64(run_->BytesDone())), SizeText(qint64(run_->BytesTotal()))));
        } else { head_->setText(Headline()); text_->setText(run_->Failed() ? tr("저장하지 못한 파일은 바뀌지 않았습니다.") : run_->Left() ? tr("남은 파일은 바뀌지 않았습니다. 이어서 저장할 수 있습니다.") : tr("모든 파일을 처리했습니다.")); }
    }
}
