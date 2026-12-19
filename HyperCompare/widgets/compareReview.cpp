#include "stdafx.h"
#include "compareWindow.hpp"
#include "largeTextView.hpp"
#include "mergeController.hpp"
#include "UniqueLibs/ProductDefaults_Compare.hpp"
#include <fmwidgets/Menu.h>
#include <ScintillaEditBase.h>
#include <Scintilla.h>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QHeaderView>
#include <QLabel>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTextBoundaryFinder>
#include <QTextLayout>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace hc::compare
{
    namespace
    {
        // All row numbers refer to the original decoded pair. No editor state is
        // borrowed: a folded row never inserts, hides or annotates Scintilla lines.
        struct ReviewText
        {
            std::array<QByteArray, 2> text_;
            std::array<Lines, 2> lines_;
            std::array<int, 2> start_{};
            std::vector<PairChange> changes_;
            std::shared_ptr<const LargeTextComparison> large_;
            bool python_ = false, merge_ = false;

            int count(int Side) const
            {
                return large_ ? int(large_->documents_[Side].index_->lineCount_) : int(lines_[Side].size());
            }
            QString line(int Side, int At) const
            {
                if (At < 0 || At >= count(Side)) return {};
                if (!large_) {
                    const auto Value = lines_[Side][At];
                    return QString::fromUtf8(Value.data(), Value.size());
                }
                const auto& Lines = large_->lines_[Side];
                const auto End = At + 1 < Lines.size() ? Lines[At + 1] : large_->documents_[Side].bytes_;
                const auto Limit = std::min<std::uint64_t>(End, Lines[At] + largeTextPageMaximum);
                return QString::fromUtf8(ReadLargeTextRange(large_->documents_[Side], Lines[At], Limit, {}))
                    + (Limit < End ? QObject::tr(" … [긴 줄 생략]") : QString{});
            }
            void index()
            {
                for (int Side = 0; Side < 2; ++Side)
                    lines_[Side] = SplitLines({text_[Side].constData(), std::size_t(text_[Side].size())});
            }
        };

        enum Rule { Space = 1, Case = 2, Comment = 4, Eol = 8 };
        struct Lexer
        {
            bool block_ = false;
            QChar quote_;
            QString key(const QString& Line, int Rules, bool Python)
            {
                QString Value;
                for (qsizetype I = 0; I < Line.size(); ++I) {
                    const auto C = Line[I], Next = I + 1 < Line.size() ? Line[I + 1] : QChar{};
                    if (C == '\r' || C == '\n') {
                        if (!(Rules & Eol)) Value += C;
                        continue;
                    }
                    if (block_) {
                        if (C == '*' && Next == '/') { block_ = false; ++I; }
                        continue;
                    }
                    if (!quote_.isNull()) {
                        Value += C;
                        if (C == '\\' && !Next.isNull()) Value += Line[++I];
                        else if (C == quote_) quote_ = QChar();
                        continue;
                    }
                    if (C == '"' || C == '\'' || C == QChar(96)) { quote_ = C; Value += C; continue; }
                    if (Rules & Comment) {
                        if (!Python && C == '/' && Next == '*') { ++I; block_ = true; continue; }
                        if (Python ? C == '#' : C == '/' && Next == '/') {
                            while (I + 1 < Line.size() && Line[I + 1] != '\r' && Line[I + 1] != '\n') ++I;
                            continue;
                        }
                    }
                    if (!(Rules & Space) || !C.isSpace()) Value += (Rules & Case) ? C.toCaseFolded() : C;
                }
                return Value;
            }
        };
        struct Row { int left_, right_; bool raw_, important_; int hidden_ = 0; };
        class ReviewModel final : public QAbstractTableModel
        {
        public:
            explicit ReviewModel(QObject* Parent) : QAbstractTableModel(Parent) {}
            const ReviewText* text_ = nullptr;
            std::vector<Row> rows_;
            std::vector<int> visible_;
            int unit_ = 2, raw_ = 0, important_ = 0;
            int rowCount(const QModelIndex& = {}) const override { return int(visible_.size()); }
            int columnCount(const QModelIndex& = {}) const override { return 4; }
            QVariant headerData(int Section, Qt::Orientation Orientation, int Role) const override
            {
                if (Orientation != Qt::Horizontal || Role != Qt::DisplayRole) return {};
                return QStringList{"#", tr("왼쪽"), "#", tr("오른쪽")}.value(Section);
            }
            QVariant data(const QModelIndex& Index, int Role) const override
            {
                if (!Index.isValid() || Index.row() >= rowCount()) return {};
                const auto& Item = rows_[visible_[Index.row()]];
                if (Role == Qt::BackgroundRole && Item.raw_ && !Item.hidden_)
                    return QBrush(Item.important_ ? QColor(229, 143, 42, 55) : QColor(128, 128, 128, 40));
                if (Role != Qt::DisplayRole && Role != Qt::AccessibleTextRole) return {};
                const int Side = Index.column() / 2, At = Side ? Item.right_ : Item.left_;
                if (Item.hidden_) return Index.column() % 2 ? tr("▸ %1줄 숨김 · 두 번 눌러 펼치기").arg(Item.hidden_) : QString{};
                if (At < 0) return {};
                if (!(Index.column() % 2)) return At + text_->start_[Side] + 1;
                try {
                    auto Line = text_->line(Side, At);
                    Line.replace("\r", "␍"); Line.replace("\n", "↵"); Line.replace('\t', "    ");
                    return Line;
                } catch (const std::exception& Error) { return tr("읽기 실패 · ") + QString::fromUtf8(Error.what()); }
            }
            void Fold()
            {
                beginResetModel();
                rows_[0].hidden_ = int(rows_.size());
                visible_ = {0};
                endResetModel();
            }
            void expand(int RowIndex)
            {
                if (RowIndex < 0 || RowIndex >= rowCount()) return;
                const int First = visible_[RowIndex], Count = rows_[First].hidden_;
                if (!Count) return;
                beginResetModel();
                rows_[First].hidden_ = 0;
                visible_.insert(visible_.begin() + RowIndex, Count - 1, First);
                for (int I = 0; I < Count; ++I) visible_[RowIndex + I] = First + I;
                endResetModel();
            }
            void rebuild(const ReviewText& Text, int Mode, int Rules, int Unit)
            {
                std::vector<Row> Rows;
                std::vector<int> Visible;
                int Left = 0, Right = 0, Raw = 0, Important = 0;
                Lexer A, B;
                auto Add = [&](int L, int R, bool Changed) {
                    bool Significant = Changed;
                    if (Rules) {
                        auto First = A.key(Text.line(0, L), Rules, Text.python_);
                        auto Second = B.key(Text.line(1, R), Rules, Text.python_);
                        Significant = Changed && First != Second;
                    }
                    Rows.push_back({L, R, Changed, Significant});
                    Raw += Changed; Important += Significant;
                };
                for (const auto& Change : Text.changes_) {
                    while (Left < int(Change.begin_)) Add(Left++, Right++, false);
                    while (Left < int(Change.end_) || Right < int(Change.otherEnd_))
                        Add(Left < int(Change.end_) ? Left++ : -1, Right < int(Change.otherEnd_) ? Right++ : -1, true);
                }
                while (Left < Text.count(0)) Add(Left++, Right++, false);
                const int Count = int(Rows.size());
                // Merge review keeps every original difference visible, including
                // conflicts whose only distinction is whitespace or punctuation.
                auto Hit = [&](int I) { return Text.merge_ ? Rows[I].raw_ : Rows[I].important_; };
                int Gap = -1;
                for (int I = 0; I < Count; ++I) {
                    bool Show = Mode == 0 || (Mode == 3 ? !Hit(I) : Hit(I));
                    if (Mode == 2)
                        for (int J = std::max(0, I - 3); J <= std::min(Count - 1, I + 3); ++J) Show |= Hit(J);
                    if (Show) { Visible.push_back(I); Gap = -1; }
                    else {
                        if (Gap < 0) { Gap = I; Visible.push_back(I); }
                        ++Rows[Gap].hidden_;
                    }
                }
                beginResetModel();
                text_ = &Text; unit_ = Unit; raw_ = Raw; important_ = Important;
                rows_.swap(Rows); visible_.swap(Visible);
                endResetModel();
            }
        };
        class DetailDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                const auto& Model = *static_cast<const ReviewModel*>(Index.model());
                const auto& Item = Model.rows_[Model.visible_[Index.row()]];
                if (!Item.raw_ || Item.hidden_ || !Model.unit_ || Item.left_ < 0 || Item.right_ < 0)
                    return QStyledItemDelegate::paint(Painter, Option, Index);
                const auto Line = Index.data().toString(), Other = Index.siblingAtColumn(4 - Index.column()).data().toString();
                if (Line.size() > 4096 || Other.size() > 4096 || Line == Other)
                    return QStyledItemDelegate::paint(Painter, Option, Index);
                int Begin = 0, End = int(Line.size()), Last = int(Other.size());
                while (Begin < std::min(End, Last) && Line[Begin] == Other[Begin]) ++Begin;
                while (End > Begin && Last > Begin && Line[End - 1] == Other[Last - 1]) { --End; --Last; }
                QTextBoundaryFinder Finder(Model.unit_ == 1 ? QTextBoundaryFinder::Word : QTextBoundaryFinder::Grapheme, Line);
                Finder.setPosition(Begin);
                if (!Finder.isAtBoundary()) Begin = int(Finder.toPreviousBoundary());
                Finder.setPosition(End);
                if (!Finder.isAtBoundary()) End = int(Finder.toNextBoundary());
                QStyleOptionViewItem Style = Option;
                initStyleOption(&Style, Index); Style.text.clear();
                Painter->save(); Painter->setClipRect(Option.rect);
                Option.widget->style()->drawControl(QStyle::CE_ItemViewItem, &Style, Painter, Option.widget);
                QTextLayout Layout(Line, Option.font); Layout.beginLayout(); auto Run = Layout.createLine(); if (Run.isValid()) Run.setLineWidth(100000); Layout.endLayout();
                if (Run.isValid()) {
                    QTextCharFormat Format; Format.setBackground(QColor(231, 115, 12, 126));
                    Painter->setPen(Option.palette.color(Option.state & QStyle::State_Selected ? QPalette::HighlightedText : QPalette::Text));
                    Layout.draw(Painter, Option.rect.topLeft() + QPointF(4, (Option.rect.height() - Run.height()) / 2),
                        {{Begin, End - Begin, Format}});
                }
                Painter->restore();
            }
        };
    }

    void CompareWindow::openReview()
    {
        if (busy() || (dynamic_cast<LargeTextView*>(extensionView_) && !static_cast<LargeTextView*>(extensionView_)->CanExport())) return;
        ReviewText Text, Function;
        auto* Pair = currentPair();
        if (auto* Large = dynamic_cast<LargeTextView*>(extensionView_)) {
            Text.large_ = Large->ReviewData();
            for (const auto& Edit : Text.large_->changes_)
                Text.changes_.push_back({Edit.begin_, Edit.end_, Edit.otherBegin_, Edit.otherEnd_});
            Text.merge_ = Text.large_->session_ && Text.large_->session_->result_ >= 0;
        } else {
            if (!Pair) return;
            for (int Side = 0; Side < 2; ++Side) Text.text_[Side] = result_.inputs_[Pair->inputs_[Side]].utf8_;
            Text.index(); Text.changes_ = Pair->changes_; Text.merge_ = merge_ != nullptr;
            Text.python_ = editors_[Pair->inputs_[0]]->property("compareLanguage") == "python";
        }
        QDialog Dialog(this); Dialog.setObjectName("textReview"); Dialog.setWindowTitle(tr("비교 검토 · 읽기 전용"));
        Dialog.resize(1150, 700);
        auto* Layout = new QVBoxLayout(&Dialog);
        auto* Bar = new QHBoxLayout; Layout->addLayout(Bar);
        auto* Mode = new QComboBox(&Dialog); Mode->setObjectName("reviewMode"); Bar->addWidget(Mode);
        Mode->addItems({tr("전체"), tr("차이만"), tr("문맥 ±3")});
        if (!Text.merge_) Mode->addItem(tr("동일만"));
        auto* Unit = new QComboBox(&Dialog); Unit->setObjectName("reviewUnit"); Bar->addWidget(Unit);
        Unit->addItems({tr("줄 강조"), tr("단어 강조"), tr("문자 강조")});
        QList<QCheckBox*> Checks;
        for (const auto& Title : {tr("공백 무시"), tr("대소문자 무시"), tr("주석 무시"), tr("개행 무시")}) {
            auto* Check = new QCheckBox(Title, &Dialog); Bar->addWidget(Check);
            Check->setObjectName(QString("reviewRule%1").arg(Checks.size()));
            Check->setEnabled(!Text.large_); Checks.append(Check);
        }
        Bar->addStretch();
        auto* Summary = new QLabel(&Dialog); Summary->setObjectName("reviewSummary"); Summary->setTextFormat(Qt::PlainText); Layout->addWidget(Summary);
        auto* Split = new QSplitter(&Dialog); Layout->addWidget(Split, 1);
        auto* Panel = new QWidget(Split); auto* Column = new QVBoxLayout(Panel);
        auto* Only = new QCheckBox(tr("변경 함수만"), Panel); Column->addWidget(Only); Only->setChecked(true);
        auto* Tree = new QTreeWidget(Panel); Tree->setObjectName("reviewFunctions");
        Tree->setHeaderLabels({tr("클래스 / 함수"), tr("대응 줄")}); Column->addWidget(Tree);
        auto* Reset = new QPushButton(tr("원문 전체"), Panel); Column->addWidget(Reset);
        auto* Fold = new QPushButton(tr("대응 함수 함께 접기"), Panel); Fold->setCheckable(true); Fold->setObjectName("reviewFold"); Fold->setEnabled(false); Column->addWidget(Fold);
        auto* Table = new QTableView(Split); Table->setObjectName("reviewRows"); Table->setFont(textFont_);
        auto* Model = new ReviewModel(Table); Table->setModel(Model);
        Table->verticalHeader()->hide(); Table->setWordWrap(false);
        Table->setSelectionBehavior(QAbstractItemView::SelectRows);
        for (int Col : {1, 3}) {
            Table->setItemDelegateForColumn(Col, new DetailDelegate(Table));
            Table->horizontalHeader()->setSectionResizeMode(Col, QHeaderView::Stretch);
            Table->setColumnWidth(Col - 1, 70);
        }
        Split->setSizes({260, 850});
        const auto Pairs = result_.semantic_["pairs"].toArray(), Docs = result_.semantic_["documents"].toArray();
        const auto Relations = Pairs.at(pairIndex_).toObject()["relations"].toArray();
        Panel->setVisible(!Relations.isEmpty() && !Text.merge_ && Pair && !Text.large_);
        QString Path;
        bool Detail = false;
        auto Refresh = [&] {
            const auto& Current = Detail ? Function : Text;
            int Rules = 0;
            for (int I = 0; I < Checks.size(); ++I) if (Checks[I]->isChecked()) Rules |= 1 << I;
            reviewOptions_ = {{"mode", Mode->currentIndex()}, {"unit", Unit->currentIndex()}, {"rules", Rules}};
            Model->rebuild(Current, Mode->currentIndex(), Rules, Unit->currentIndex());
            if (Fold->isChecked() && Detail && Model->rows_.size() > 1) {
                Model->Fold();
            }
            Summary->setText(Path + tr("원본 차이 %1줄 · 규칙 적용 %2줄 · 덜 중요한 차이 %3줄")
                .arg(Model->raw_).arg(Model->important_).arg(Model->raw_ - Model->important_)
                + (Text.merge_ ? tr(" · 병합 시 원본 차이 항상 표시") : QString{})
                + (Text.large_ ? tr(" · 대용량은 원본 기준") : QString{}));
        };
        Mode->setCurrentIndex(qBound(0, reviewOptions_["mode"].toInt(2), Mode->count() - 1));
        Unit->setCurrentIndex(qBound(0, reviewOptions_["unit"].toInt(2), 2));
        for (int I = 0; I < Checks.size(); ++I) {
            Checks[I]->setChecked(!Text.large_ && (reviewOptions_["rules"].toInt() & (1 << I)));
            connect(Checks[I], &QCheckBox::toggled, &Dialog, Refresh);
        }
        connect(Mode, &QComboBox::currentIndexChanged, &Dialog, Refresh);
        connect(Unit, &QComboBox::currentIndexChanged, &Dialog, Refresh);
        connect(Fold, &QPushButton::toggled, &Dialog, Refresh);
        connect(Table, &QTableView::doubleClicked, &Dialog, [&](const QModelIndex& Index) {
            if (Fold->isChecked()) Fold->setChecked(false); else Model->expand(Index.row());
        });
        auto Full = [&] { Detail = false; Path.clear(); Fold->setChecked(false); Fold->setEnabled(false); Refresh(); };
        connect(Reset, &QPushButton::clicked, &Dialog, Full);
        QHash<QString, QTreeWidgetItem*> Groups;
        if (!Panel->isHidden()) {
            for (const auto& Value : Relations) {
                const auto Relation = Value.toObject();
                const auto Name = Relation["name"].toString(), Scope = Name.contains("::") ? Name.section("::", 0, -2) : tr("전역");
                if (!Groups.contains(Scope)) Groups[Scope] = new QTreeWidgetItem(Tree, {Scope});
                auto* Node = new QTreeWidgetItem(Groups[Scope], {Name.section("::", -1)});
                QStringList Positions;
                for (int Side = 0; Side < 2; ++Side) {
                    const auto Fn = Docs.at(Pair->inputs_[Side]).toObject()["functions"].toArray().at(Relation[Side ? "right" : "left"].toInt(-1)).toObject();
                    Node->setData(0, Qt::UserRole + Side, Fn);
                    Positions << (Fn.isEmpty() ? "—" : QString::number(Fn["line"].toInt() + 1));
                }
                Node->setText(1, Positions.join(" ↔ "));
                Node->setToolTip(0, Name + " · " + Relation["status"].toString());
                Node->setData(1, Qt::UserRole, Relation["status"].toString());
            }
            Tree->expandAll();
        }
        auto Filter = [&] {
            for (auto* Group : Groups) {
                bool Any = false;
                for (int I = 0; I < Group->childCount(); ++I) {
                    auto* Child = Group->child(I);
                    Child->setHidden(Only->isChecked() && Child->data(1, Qt::UserRole) == "Unchanged");
                    Any |= !Child->isHidden();
                }
                Group->setHidden(!Any);
            }
        };
        Filter(); connect(Only, &QCheckBox::toggled, &Dialog, Filter);
        connect(Tree, &QTreeWidget::currentItemChanged, &Dialog, [&](QTreeWidgetItem* Item) {
            if (!Item || !Item->parent()) return;
            Detail = false; Fold->setChecked(false); Fold->setEnabled(false);
            for (int Side = 0; Side < 2; ++Side) {
                const auto Fn = Item->data(0, Qt::UserRole + Side).toJsonObject();
                if (Fn.isEmpty() || Item->data(1, Qt::UserRole) == "Ambiguous") {
                    Path = tr("대응 불확실 · 원문 표시  "); Refresh(); return;
                }
                const auto First = Fn["begin"].toInteger();
                Function.text_[Side] = Text.text_[Side].mid(First, Fn["end"].toInteger() - First);
                Function.start_[Side] = Fn["line"].toInt();
            }
            try {
                Function.index(); Function.python_ = Text.python_; Function.changes_.clear();
                auto View = [&](int Side) { return std::string_view(Function.text_[Side].constData(), Function.text_[Side].size()); };
                for (const auto& Edit : Diff(View(0), View(1)))
                    Function.changes_.push_back({Edit.begin_, Edit.end_, Edit.otherBegin_, Edit.otherEnd_});
                Detail = true; Fold->setEnabled(true); Path = Item->toolTip(0) + "   ";
            } catch (const std::exception&) { Path = tr("함수 분석 한도 · 원문 표시  "); }
            Refresh();
        });
        Refresh(); Dialog.exec();
    }
    void CompareWindow::setupReview()
    {
        // 메뉴 단색 그림(fm.menuIcon)을 그리도록 fm::ui::Menu — 그림 키는 생성자가 다른 메뉴와 함께 붙인다
        auto* Menu = new fm::ui::Menu(tr("검토"), menuBar()); menuBar()->addMenu(Menu);
        auto* Review = Menu->addAction(tr("차이 · 문맥 · 함수 비교…"), this, &CompareWindow::openReview);
        Review->setObjectName("openReview"); Review->setShortcut(QKeySequence(hc::defaults::compare::AuxiliaryShortcut("review.open")));
        for (int Direction : {0, 1, -1}) {
            auto* Action = Menu->addAction(Direction == 0 ? tr("책갈피 전환") : Direction > 0 ? tr("다음 책갈피") : tr("이전 책갈피"), this, [this, Direction] {
                if (busy()) return;
                for (auto* Editor : editors_) {
                    if (!Editor->hasFocus()) continue;
                    constexpr int Marker = 16, Mask = 1 << Marker;
                    const int At = int(Editor->send(SCI_LINEFROMPOSITION, Editor->send(SCI_GETCURRENTPOS)));
                    if (Direction == 0) {
                        Editor->send(SCI_MARKERDEFINE, Marker, SC_MARK_BOOKMARK);
                        Editor->send(SCI_MARKERSETBACK, Marker, 0x30A6F2);
                        Editor->send((Editor->send(SCI_MARKERGET, At) & Mask) ? SCI_MARKERDELETE : SCI_MARKERADD, At, Marker);
                    } else {
                        const int Command = Direction > 0 ? SCI_MARKERNEXT : SCI_MARKERPREVIOUS;
                        int Target = At + Direction < 0 ? -1 : int(Editor->send(Command, At + Direction, Mask));
                        if (Target < 0) Target = int(Editor->send(Command, Direction > 0 ? 0 : Editor->send(SCI_GETLINECOUNT) - 1, Mask));
                        if (Target >= 0) Editor->send(SCI_GOTOLINE, Target);
                    }
                    return;
                }
            });
            Action->setObjectName(QString("reviewBookmark%1").arg(Direction));
            const auto Id = Direction == 0 ? "review.toggleBookmark" : Direction > 0 ? "review.nextBookmark" : "review.previousBookmark";
            Action->setShortcut(QKeySequence(hc::defaults::compare::AuxiliaryShortcut(Id)));
        }
        auto* Compact = Menu->addAction(tr("활성 비교 쌍과 RESULT만 표시"));
        Compact->setObjectName("compactPair"); Compact->setCheckable(true);
        connect(Compact, &QAction::toggled, this, [this] { updatePairVisibility(); });
        setupExchange(Menu);
        connect(Menu, &QMenu::aboutToShow, this, [this, Review, Compact] {
            Review->setEnabled(!busy() && (currentPair() || dynamic_cast<LargeTextView*>(extensionView_)));
            Compact->setEnabled(currentPair() && result_.inputs_.size() == 3);
        });
    }
    void CompareWindow::updatePairVisibility()
    {
        const auto* Pair = currentPair();
        if (!Pair || result_.inputs_.size() != 3) return;
        const bool Compact = findChild<QAction*>("compactPair")->isChecked();
        for (int Index = 0; Index < editors_.size(); ++Index)
            editors_[Index]->parentWidget()->setVisible(!Compact || editors_[Index] == output_ || Pair->inputs_[0] == Index || Pair->inputs_[1] == Index);
    }
}
