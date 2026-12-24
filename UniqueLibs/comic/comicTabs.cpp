#include "stdafx.h"
#include "comicTabs.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicTable.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLocale>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QSyntaxHighlighter>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/ProgressBar.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/ValueInputs.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicTabs, "hc.comic.tabs")

namespace hc::comic
{
    using namespace fm::ui;
    using fm::style::Token;

    namespace
    {
        void Look(QTableView* Table)
        {
            DressTable(Table); Table->horizontalHeader()->setMinimumSectionSize(40); Table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        }
        QColor Shade(const QWidget* Of, Token Name) { return fm::style::themeColorsFor(Of)[Name]; }
    }

    VolumeTable::VolumeTable(ComicSession* Session, QWidget* Parent) : QTableWidget(Parent), session_(Session)
    {
        setObjectName("comicVolumes"); setAccessibleName(tr("권별 값"));
        setColumnCount(ColumnCount); setHorizontalHeaderLabels({tr("파일"), tr("권"), tr("출간일"), QStringLiteral("ISBN"), tr("저장할 때")});
        Look(this);
        setSelectionMode(QAbstractItemView::SingleSelection); setEditTriggers(DoubleClicked | EditKeyPressed | AnyKeyPressed | SelectedClicked);
        auto* Header = horizontalHeader();
        Header->setSectionResizeMode(QHeaderView::Fixed); Header->setSectionResizeMode(File, QHeaderView::Stretch);
        setColumnWidth(Volume, 56); setColumnWidth(Date, 112); setColumnWidth(Gtin, 128); setColumnWidth(Effect, 136);
        connect(this, &QTableWidget::itemChanged, this, &VolumeTable::changed);
        connect(Session, &ComicSession::changed, this, &VolumeTable::Refresh);
    }
    QSize VolumeTable::sizeHint() const { return {480, TableHeight(this, qBound(2, rowCount(), 12))}; }
    void VolumeTable::Refresh()
    {
        if (session_->Selected().size() < 2) return;
        const QScopedValueRollback<bool> Guard(filling_, true);
        const bool Rebuild = paths_ != session_->Selected();
        if (Rebuild) { paths_ = session_->Selected(); clearContents(); setRowCount(int(paths_.size())); }
        const auto Muted = Shade(this, Token::Fg3), Bad = Shade(this, Token::Danger);
        for (int Row = 0; Row < rowCount(); ++Row) {
            const auto* Book = session_->Item(paths_[Row]);
            const auto Put = [&](int Column, const QString& Text, bool Edit, std::optional<QColor> Colour = {}, const QString& Tip = {}) {
                auto* Cell = item(Row, Column);
                if (!Cell) { Cell = new QTableWidgetItem; setItem(Row, Column, Cell); }
                if (Cell->text() != Text) Cell->setText(Text);
                const auto Flags = Qt::ItemIsSelectable | Qt::ItemIsEnabled | (Edit ? Qt::ItemIsEditable : Qt::NoItemFlags);
                if (Cell->flags() != Flags) Cell->setFlags(Flags);
                Cell->setForeground(Colour ? QBrush(*Colour) : QBrush()); Cell->setToolTip(Tip.isEmpty() ? Text : Tip);
            };
            const bool Edit = Book && Book->Ready() && !Book->Damaged() && !session_->Saving();
            Put(File, QFileInfo(paths_[Row]).fileName(), false);
            const auto Value = [&](int Column, Key Id) {
                const auto Now = session_->ViewOne(paths_[Row], Id);
                Put(Column, Now.text_, Edit, Now.valid_ ? std::nullopt : std::optional(Bad), Now.valid_ ? Now.source_.isEmpty() ? QString{} : tr("%1 · %2").arg(Now.text_, Now.source_) : Expected(Id));
            };
            Value(Volume, Key::Volume); Value(Date, Key::Date); Value(Gtin, Key::Gtin);
            if (!Book) { Put(Effect, {}, false); continue; }
            const auto Reason = Book->saveError_ ? Book->saveError_ : Book->error_;
            Put(Effect, EffectText(*session_, *Book), false, Reason ? std::optional(Bad) : Book->Ready() && Book->ChangeCount() ? std::nullopt : std::optional(Muted), Reason ? ErrorLine(*Reason) : QString{});
        }
        if (Rebuild) { updateGeometry(); if (rowCount()) setCurrentCell(0, Volume); }
    }
    void VolumeTable::changed(QTableWidgetItem* Item)
    {
        if (filling_ || Item->row() >= paths_.size()) return;
        const auto Id = Item->column() == Volume ? Key::Volume : Item->column() == Date ? Key::Date : Key::Gtin;
        const auto Path = paths_[Item->row()]; const auto Text = Item->text().trimmed();
        // The editor of the cell is still closing.
        QTimer::singleShot(0, this, [this, Path, Id, Text] {
            session_->EditOne(Path, Id, Text);
            const auto* Book = session_->Item(Path);
            emit refused(Book && Book->invalid_.contains(Id) ? QFileInfo(Path).fileName() + QStringLiteral(" · ") + Caption(Id) + QStringLiteral(": ") + Expected(Id) : QString{});
        });
    }

    QString PageTypeText(const QString& Type)
    {
        static const QHash<QString, const char*> Names{{"FrontCover", QT_TR_NOOP("앞표지")}, {"InnerCover", QT_TR_NOOP("속표지")}, {"Roundup", QT_TR_NOOP("지난 이야기")}, {"Story", QT_TR_NOOP("이야기")},
            {"Advertisement", QT_TR_NOOP("광고")}, {"Editorial", QT_TR_NOOP("편집부 글")}, {"Letters", QT_TR_NOOP("독자 편지")}, {"Preview", QT_TR_NOOP("예고")}, {"BackCover", QT_TR_NOOP("뒤표지")},
            {"Other", QT_TR_NOOP("기타")}, {"Deleted", QT_TR_NOOP("건너뛸 쪽")}};
        QStringList Out;
        for (const auto& One : (Type.isEmpty() ? QStringLiteral("Story") : Type).split(' ', Qt::SkipEmptyParts)) { const auto* Name = Names.value(One, nullptr); Out << (Name ? QObject::tr(Name) : One); }
        return Out.join(QStringLiteral(", "));
    }

    PageModel::PageModel(ComicSession* Session, QObject* Parent) : QAbstractTableModel(Parent), session_(Session) {}
    void PageModel::Refresh()
    {
        const auto* Book = session_->Single();
        QStringList Files; QList<Page> Pages; bool On = false; QString Path;
        if (Book && Book->Ready()) {
            Path = Book->path_; On = session_->UsesPages(Path); Pages = session_->Pages(Path);
            if (Book->cover_) Files << CoverEntryName(Book->book_.images_, Book->cover_->suffix_);
            for (const auto& Image : Book->book_.images_) Files << Image.name_;
        }
        if (Path == path_ && Files == files_ && Pages.size() == pages_.size()) {
            if (Pages == pages_ && On == on_) return;
            pages_ = Pages; on_ = On;
            if (!files_.isEmpty()) emit dataChanged(index(0, 0), index(rowCount() - 1, ColumnCount - 1));
            return;
        }
        beginResetModel(); path_ = Path; files_ = Files; pages_ = Pages; on_ = On; endResetModel();
    }
    int PageModel::rowCount(const QModelIndex& Parent) const { return Parent.isValid() ? 0 : int(files_.size()); }
    const Page* PageModel::At(int Row) const
    {
        const auto Found = std::ranges::find(pages_, Row, &Page::image_);
        return Found == pages_.end() ? nullptr : &*Found;
    }
    QVariant PageModel::data(const QModelIndex& Index, int Role) const
    {
        if (!Index.isValid() || Index.row() >= files_.size()) return {};
        const auto* Value = At(Index.row());
        if (Role == Qt::TextAlignmentRole) return int(Index.column() == Number ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
        if (Role == Qt::ToolTipRole && Index.column() == File) return files_[Index.row()];
        if (Role != Qt::DisplayRole && Role != Qt::EditRole) return {};
        switch (Index.column()) {
        case Number: return Index.row() + 1;
        case File: return files_[Index.row()].section('/', -1);
        case Type: return Role == Qt::EditRole ? (Value ? Value->type_ : QString{}) : Value ? PageTypeText(Value->type_) : QString{};
        case Size: return Value && Value->width_ > 0 && Value->height_ > 0 ? QStringLiteral("%1×%2").arg(Value->width_).arg(Value->height_) : QString{};
        case Mark: {
            if (!Value) return {};
            if (Role == Qt::EditRole) return Value->bookmark_;
            QStringList Out;
            if (Value->doublePage_) Out << tr("두 쪽 그림");
            if (!Value->bookmark_.isEmpty()) Out << tr("책갈피 %1").arg(Value->bookmark_);
            return Out.join(QStringLiteral(" · "));
        }
        default: return {};
        }
    }
    Qt::ItemFlags PageModel::flags(const QModelIndex& Index) const
    {
        auto Out = QAbstractTableModel::flags(Index);
        if (!on_ || session_->Saving()) return Out & ~Qt::ItemIsEnabled;
        return Index.column() == Type || Index.column() == Mark ? Out | Qt::ItemIsEditable : Out;
    }
    QVariant PageModel::headerData(int Section, Qt::Orientation Way, int Role) const
    {
        if (Way != Qt::Horizontal) return {};
        if (Role == Qt::TextAlignmentRole) return int(Section == Number ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter);
        if (Role != Qt::DisplayRole) return {};
        return QStringList{tr("쪽"), tr("그림 파일"), tr("종류"), tr("크기"), tr("표시")}.value(Section);
    }
    void PageModel::Change(const QList<int>& Rows, const std::function<void(Page&)>& Edit)
    {
        auto Next = pages_;
        for (const int Row : Rows) {
            auto Found = std::ranges::find(Next, Row, &Page::image_);
            if (Found == Next.end()) {
                Page New; New.image_ = Row;
                Found = Next.insert(std::ranges::lower_bound(Next, Row, {}, &Page::image_), New);
            }
            Edit(*Found);
        }
        if (Next != pages_) session_->SetPages(path_, Next);
    }
    bool PageModel::setData(const QModelIndex& Index, const QVariant& Value, int Role)
    {
        if (Role != Qt::EditRole || !(flags(Index) & Qt::ItemIsEditable)) return false;
        const auto Text = Value.toString().trimmed();
        if (Index.column() == Type) Change({Index.row()}, [&](Page& One) { One.type_ = Text; });
        else Change({Index.row()}, [&](Page& One) { One.bookmark_ = Text; });
        return true;
    }

    namespace
    {
        class PageDelegate final : public CellDelegate
        {
        public:
            using CellDelegate::CellDelegate;
            QWidget* createEditor(QWidget* Parent, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                if (Index.column() != PageModel::Type) return QStyledItemDelegate::createEditor(Parent, Option, Index);
                auto* Box = new ChoiceBox(Parent);
                for (const auto& Type : PageTypes()) Box->addItem(PageTypeText(Type), Type);
                connect(Box, &QComboBox::activated, this, [this, Box] {
                    auto* Self = const_cast<PageDelegate*>(this);
                    emit Self->commitData(Box); emit Self->closeEditor(Box);
                });
                QTimer::singleShot(0, Box, &QComboBox::showPopup);
                return Box;
            }
            void setEditorData(QWidget* Editor, const QModelIndex& Index) const override
            {
                auto* Box = qobject_cast<ChoiceBox*>(Editor);
                if (!Box) { QStyledItemDelegate::setEditorData(Editor, Index); return; }
                const auto Now = Index.data(Qt::EditRole).toString();
                const int At = Box->findData(Now.isEmpty() ? QStringLiteral("Story") : Now);
                if (At >= 0) Box->setCurrentIndex(At); else { Box->addItem(PageTypeText(Now), Now); Box->setCurrentIndex(Box->count() - 1); }
            }
            void setModelData(QWidget* Editor, QAbstractItemModel* Model, const QModelIndex& Index) const override
            {
                if (auto* Box = qobject_cast<ChoiceBox*>(Editor)) Model->setData(Index, Box->currentData()); else QStyledItemDelegate::setModelData(Editor, Model, Index);
            }
        };
        class XmlColours final : public QSyntaxHighlighter
        {
        public:
            using QSyntaxHighlighter::QSyntaxHighlighter;
            QColor name_, text_, comment_;
        protected:
            void highlightBlock(const QString& Line) override
            {
                static const QRegularExpression Name(QStringLiteral("</?([\\w:.-]+)|([\\w:.-]+)(?==\")|<\\?xml")), Text(QStringLiteral("\"[^\"]*\"(?=[^<>]*>)"));
                for (auto It = Name.globalMatch(Line); It.hasNext();) {
                    const auto Hit = It.next();
                    const int Group = Hit.capturedStart(1) >= 0 ? 1 : Hit.capturedStart(2) >= 0 ? 2 : 0;
                    if (Group) setFormat(int(Hit.capturedStart(Group)), int(Hit.capturedLength(Group)), name_);
                }
                for (auto It = Text.globalMatch(Line); It.hasNext();) { const auto Hit = It.next(); setFormat(int(Hit.capturedStart()), int(Hit.capturedLength()), text_); }
                if (const auto Start = Line.indexOf(QStringLiteral("<!--")); Start >= 0) setFormat(int(Start), int(Line.size() - Start), comment_);
            }
        };
    }

    PageTab::PageTab(ComicSession* Session, QWidget* Parent) : QWidget(Parent), session_(Session)
    {
        setObjectName("comicPages");
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(16, 8, 16, 8); Root->setSpacing(8);
        auto* Line = new QHBoxLayout; Line->setSpacing(8);
        use_ = new QCheckBox(tr("ComicInfo에 쪽 정보 넣기")); use_->setObjectName("comicPagesUse");
        fill_ = new Button(tr("자동으로 채우기")); fill_->setObjectName("comicPagesFill"); fill_->setCompact(true);
        fill_->setToolTip(tr("그림의 크기를 읽고, 첫 쪽은 앞표지, 가로로 긴 쪽은 두 쪽 그림으로 표시합니다."));
        Line->addWidget(use_, 1); Line->addWidget(fill_);
        progress_ = new ProgressBar; progress_->setThickness(ProgressBar::ThinBar); progress_->setTextVisible(false); progress_->setRange(0, 1000); progress_->hide();
        model_ = new PageModel(Session, this);
        table_ = new QTableView; table_->setObjectName("comicPageTable"); table_->setAccessibleName(tr("쪽")); table_->setModel(model_); Look(table_);
        table_->setItemDelegate(new PageDelegate(table_)); table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        table_->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed | QAbstractItemView::SelectedClicked);
        auto* Header = table_->horizontalHeader(); Header->setSectionResizeMode(QHeaderView::Fixed); Header->setSectionResizeMode(PageModel::File, QHeaderView::Stretch);
        table_->setColumnWidth(PageModel::Number, 56); table_->setColumnWidth(PageModel::Type, 136); table_->setColumnWidth(PageModel::Size, 112); table_->setColumnWidth(PageModel::Mark, 152);
        table_->setContextMenuPolicy(Qt::CustomContextMenu);
        Root->addLayout(Line); Root->addWidget(progress_); Root->addWidget(table_, 1);
        connect(use_, &QCheckBox::clicked, this, [this](bool On) { if (const auto* Book = session_->Single()) { session_->UsePages(Book->path_, On); if (On) Shown(); } });
        connect(fill_, &Button::clicked, this, [this] { if (const auto* Book = session_->Single()) session_->FillPages(Book->path_); });
        connect(table_, &QWidget::customContextMenuRequested, this, &PageTab::menu);
        connect(Session, &ComicSession::changed, this, &PageTab::Refresh);
        connect(Session, &ComicSession::scanProgress, this, [this](const QString& Path, int Done) {
            const auto* Book = session_->Single(); if (Book && Book->path_ == Path) progress_->setValue(Done);
        });
        Refresh();
    }
    void PageTab::Refresh()
    {
        model_->Refresh();
        const auto* Book = session_->Single(); const bool Ready = Book && Book->Ready() && !Book->Damaged();
        use_->setEnabled(Ready && !session_->Saving()); use_->setChecked(Ready && session_->UsesPages(Book->path_));
        fill_->setEnabled(use_->isEnabled() && use_->isChecked() && !Book->scanning_); progress_->setVisible(Book && Book->scanning_);
    }
    void PageTab::Shown()
    {
        const auto* Book = session_->Single();
        if (Book && Book->Ready() && !Book->Damaged() && session_->UsesPages(Book->path_)) session_->ScanPages(Book->path_);
    }
    void PageTab::SelectPage(int Row) { table_->setCurrentIndex(model_->index(Row, PageModel::Type)); table_->scrollTo(table_->currentIndex()); table_->setFocus(); }
    QString PageTab::Summary() const
    {
        const auto* Book = session_->Single(); if (!Book || !Book->Ready()) return {};
        if (Book->scanning_) return tr("그림 크기를 읽는 중…");
        int Double = 0; for (int Row = 0; Row < model_->rowCount(); ++Row) if (const auto* Value = model_->At(Row); Value && Value->doublePage_) ++Double;
        return tr("쪽 %1개").arg(QLocale().toString(model_->rowCount())) + (Double ? tr(" · 두 쪽 그림 %1개").arg(Double) : QString{});
    }
    void PageTab::menu(QPoint At)
    {
        QList<int> Rows; for (const auto& Index : table_->selectionModel()->selectedRows()) Rows << Index.row();
        std::ranges::sort(Rows);
        if (Rows.isEmpty() || !use_->isChecked() || session_->Saving()) return;
        QMenu Menu(this); const auto* First = model_->At(Rows.front()); const auto Now = First && !First->type_.isEmpty() ? First->type_ : QStringLiteral("Story");
        for (const auto& Type : PageTypes()) {
            auto* Item = Menu.addAction(PageTypeText(Type), this, [this, Rows, Type] { model_->Change(Rows, [&](Page& One) { One.type_ = Type == "Story" ? QString{} : Type; }); });
            Item->setCheckable(true); Item->setChecked(Now == Type);
        }
        Menu.addSeparator();
        const bool Double = First && First->doublePage_;
        auto* Wide = Menu.addAction(tr("두 쪽 그림"), this, [this, Rows, Double] { model_->Change(Rows, [&](Page& One) { One.doublePage_ = !Double; }); }); Wide->setCheckable(true); Wide->setChecked(Double);
        auto* Marked = Menu.addAction(tr("책갈피…"), this, [this, Row = Rows.front()] { table_->edit(model_->index(Row, PageModel::Mark)); }); Marked->setEnabled(Rows.size() == 1);
        Menu.exec(table_->viewport()->mapToGlobal(At));
    }

    QList<DiffLine> CompareLines(const QStringList& Before, const QStringList& After)
    {
        using Kind = DiffLine::Kind;
        QList<DiffLine> Out;
        qsizetype Head = 0; while (Head < Before.size() && Head < After.size() && Before[Head] == After[Head]) Out << DiffLine{Kind::Same, After[Head++]};
        qsizetype Tail = 0; while (Tail < Before.size() - Head && Tail < After.size() - Head && Before[Before.size() - 1 - Tail] == After[After.size() - 1 - Tail]) ++Tail;
        const auto N = Before.size() - Head - Tail, M = After.size() - Head - Tail;
        if (N * M > 4'000'000) {
            // Too long for a table: everything between the equal ends changed.
            for (qsizetype I = 0; I < N; ++I) Out << DiffLine{Kind::Removed, Before[Head + I]};
            for (qsizetype I = 0; I < M; ++I) Out << DiffLine{Kind::Added, After[Head + I]};
        } else {
            std::vector<int> Length(size_t((N + 1) * (M + 1)), 0);
            const auto At = [&](qsizetype I, qsizetype J) -> int& { return Length[size_t(I * (M + 1) + J)]; };
            for (auto I = N - 1; I >= 0; --I) for (auto J = M - 1; J >= 0; --J) At(I, J) = Before[Head + I] == After[Head + J] ? At(I + 1, J + 1) + 1 : qMax(At(I + 1, J), At(I, J + 1));
            for (qsizetype I = 0, J = 0; I < N || J < M;) {
                if (I < N && J < M && Before[Head + I] == After[Head + J]) { Out << DiffLine{Kind::Same, After[Head + J]}; ++I; ++J; }
                else if (I < N && (J >= M || At(I + 1, J) >= At(I, J + 1))) Out << DiffLine{Kind::Removed, Before[Head + I++]};
                else Out << DiffLine{Kind::Added, After[Head + J++]};
            }
        }
        for (auto I = After.size() - Tail; I < After.size(); ++I) Out << DiffLine{Kind::Same, After[I]};
        return Out;
    }

    XmlTab::XmlTab(ComicSession* Session, QWidget* Parent) : QWidget(Parent), session_(Session)
    {
        setObjectName("comicXml");
        auto* Root = new QVBoxLayout(this); Root->setContentsMargins(16, 8, 16, 8); Root->setSpacing(8);
        auto* Line = new QHBoxLayout; Line->setSpacing(8);
        mode_ = new SegmentedControl({tr("보기"), tr("이전과 비교")}); mode_->setObjectName("comicXmlMode"); mode_->setSegmentSize(SegmentedControl::Compact); mode_->setSingleTabStop(true); mode_->setCurrentIndex(0);
        copy_ = new Button(tr("복사")); copy_->setObjectName("comicXmlCopy"); copy_->setCompact(true);
        edit_ = new Button(tr("편집기에서 열기")); edit_->setObjectName("comicXmlEdit"); edit_->setCompact(true); edit_->setToolTip(tr("편집기에서 저장하면 이 화면의 값이 바뀝니다."));
        Line->addWidget(mode_); Line->addStretch(1); Line->addWidget(copy_); Line->addWidget(edit_);
        text_ = new QPlainTextEdit; text_->setObjectName("comicXmlText"); text_->setAccessibleName("ComicInfo.xml"); text_->setReadOnly(true); text_->setLineWrapMode(QPlainTextEdit::NoWrap);
        text_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        auto Face = QFont(QStringList{QStringLiteral("Cascadia Mono"), QStringLiteral("D2Coding"), QStringLiteral("Consolas")}); Face.setStyleHint(QFont::Monospace); text_->setFont(fm::style::pixelFont(Face, 14));
        auto* Colours = new XmlColours(text_->document());
        const auto Paint = [this, Colours] {
            Colours->name_ = Shade(this, Token::KCode); Colours->text_ = Shade(this, Token::Ok); Colours->comment_ = Shade(this, Token::Fg3); Colours->rehighlight();
            shownMode_ = -1; Refresh();
        };
        Root->addLayout(Line); Root->addWidget(text_, 1);
        connect(mode_, &SegmentedControl::currentIndexChanged, this, &XmlTab::Refresh);
        connect(copy_, &Button::clicked, this, [this] { QGuiApplication::clipboard()->setText(QString::fromUtf8(shownBytes_)); });
        connect(edit_, &Button::clicked, this, [this] { if (const auto* Book = session_->Single()) emit editRequested(Book->path_); });
        connect(Session, &ComicSession::changed, this, &XmlTab::Refresh);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, Paint);
        Paint();
    }
    void XmlTab::Shown()
    {
        const auto* Book = session_->Single();
        if (Book && Book->Ready() && !Book->Damaged() && session_->UsesPages(Book->path_)) session_->ScanPages(Book->path_);
        Refresh();
    }
    void XmlTab::Refresh()
    {
        const auto* Book = session_->Single(); const bool Ready = Book && Book->Ready();
        copy_->setEnabled(Ready); edit_->setEnabled(Ready && !session_->Saving());
        const auto Before = Ready ? Book->book_.infoBytes_ : QByteArray{};
        // A document which cannot be read is shown as it is.
        const auto Now = !Ready ? QByteArray{} : Book->Damaged() ? Before : session_->Document(Book->path_);
        mode_->setEnabled(Ready && !Before.isEmpty() && !Book->Damaged());
        const int Mode = mode_->isEnabled() ? mode_->currentIndex() : 0;
        if (Mode == shownMode_ && Now == shownBytes_ && Before == shownBefore_) return;
        shownMode_ = Mode; shownBytes_ = Now; shownBefore_ = Before;
        issue_.clear();
        if (Ready) {
            if (Book->Damaged()) issue_ = Book->book_.failure_.message_.isEmpty() ? tr("XML을 읽을 수 없습니다.") : Book->book_.failure_.message_;
            else if (const auto Info = ComicInfo::Parse(Now)) {
                QStringList Fields; for (const auto& Issue : Info->Validate()) if (const auto Name = FieldName(Issue.field_); !Fields.contains(Name)) Fields << Name;
                if (!Fields.isEmpty()) issue_ = tr("ComicInfo 2.1에 없는 값: %1").arg(Fields.join(QStringLiteral(", ")));
            }
        }
        QList<QTextEdit::ExtraSelection> Marks;
        const int Place = text_->verticalScrollBar()->value();
        if (Mode == 0) text_->setPlainText(QString::fromUtf8(Now));
        else {
            const auto Lines = CompareLines(QString::fromUtf8(Before).remove('\r').split('\n'), QString::fromUtf8(Now).remove('\r').split('\n'));
            QStringList Shown; for (const auto& Line : Lines) Shown << (Line.kind_ == DiffLine::Kind::Added ? QStringLiteral("+ ") : Line.kind_ == DiffLine::Kind::Removed ? QStringLiteral("- ") : QStringLiteral("  ")) + Line.text_;
            text_->setPlainText(Shown.join('\n'));
            for (qsizetype I = 0; I < Lines.size(); ++I) if (Lines[I].kind_ != DiffLine::Kind::Same) {
                QTextEdit::ExtraSelection Mark; Mark.cursor = QTextCursor(text_->document()->findBlockByNumber(int(I)));
                Mark.format.setBackground(Shade(this, Lines[I].kind_ == DiffLine::Kind::Added ? Token::OkBg : Token::DangerBg)); Mark.format.setProperty(QTextFormat::FullWidthSelection, true);
                Marks << Mark;
            }
        }
        text_->setExtraSelections(Marks); text_->verticalScrollBar()->setValue(Place);
        emit changed();
    }
}
