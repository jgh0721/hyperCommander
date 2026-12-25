#include "stdafx.h"
#include "directoryView.hpp"
#include "runtime/compareStorage.hpp"
#include <QInputDialog>
#include <QKeyEvent>
#include <QPointer>
#include <QMouseEvent>
#include "compareCommands.hpp"
#include "UniqueLibs/ProductDefaults_Compare.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <QTimer>
#include "runtime/directoryApply.hpp"
#include <QToolButton>
#include <QMenu>
#include <QAction>
#include <QInputDialog>
#include <QFileInfo>
#include <QShortcut>
#include <QtConcurrentRun>
#include "directoryTreeModel.hpp"
#include "directoryMergeDialog.hpp"
#include <QDir>
#include <QJsonDocument>
#include <QLocale>
#include <QFontMetrics>
#include <QTableView>
#include <QTreeView>
#include <QSplitter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QScopedValueRollback>
#include <QHeaderView>
#include <QLabel>
#include "commonLibs/Qt/elidedLabel.hpp"
#include <QLineEdit>
#include <QComboBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QPainter>
#include <QTableWidget>
#include <fmstyle/ThemeManager.h>

namespace hc::compare
{
    namespace
    {
        void paintRowFocus(const QAbstractItemView* View, QPainter* Painter, QRect Rect)
        {
            Rect.setLeft(0); Rect.setRight(View->viewport()->width() - 1);
            Painter->save();
            Painter->setRenderHint(QPainter::Antialiasing);
            Painter->setPen(QPen(fm::style::themeColorsFor(View)[fm::style::Token::Focus], 1.0));
            Painter->setBrush(Qt::NoBrush);
            Painter->drawRoundedRect(QRectF(Rect).adjusted(1, 1, -1, -1), 4, 4);
            Painter->restore();
        }
        class DirectoryItemDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                auto size = QStyledItemDelegate::sizeHint(Option, Index);
                size.setHeight(std::max(28, Option.fontMetrics.height() + 10)); return size;
            }
            void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                auto Cell = Option;
                Cell.state &= ~QStyle::State_HasFocus;
                QStyledItemDelegate::paint(Painter, Cell, Index);
            }
        };
        class DirectoryPaneTree final : public QTreeView
        {
        public:
            using QTreeView::QTreeView;
            std::function<void(const QModelIndex&)> pick_;
            std::function<void()> reset_;
        protected:
            void keyPressEvent(QKeyEvent* Event) override
            {
                if (Event->key() == Qt::Key_Escape && reset_) { reset_(); Event->accept(); return; }
                QTreeView::keyPressEvent(Event);
            }
            void mousePressEvent(QMouseEvent* Event) override
            {
                if (Event->button() == Qt::LeftButton && Event->modifiers() == Qt::ControlModifier) {
                    // Ctrl selects exactly one row in this pane. Do not let
                    // ExtendedSelection toggle the row again on release.
                    const auto Index = indexAt(Event->position().toPoint());
                    if (Index.isValid()) pick_(Index);
                    Event->accept();
                    return;
                }
                if (Event->button() == Qt::LeftButton) reset_();
                QTreeView::mousePressEvent(Event);
            }
            void drawRow(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                QTreeView::drawRow(Painter, Option, Index);
                if (!hasFocus() || !isActiveWindow() || Index.siblingAtColumn(0) != currentIndex().siblingAtColumn(0)) return;
                paintRowFocus(this, Painter, Option.rect);
            }
            void currentChanged(const QModelIndex& Current, const QModelIndex& Previous) override
            {
                QTreeView::currentChanged(Current, Previous);
                for (const auto& Index : {Current, Previous})
                {
                    const auto Rect = visualRect(Index);
                    if (Rect.isValid()) viewport()->update(0, Rect.y(), viewport()->width(), Rect.height());
                }
            }
        };
        class DirectoryTable final : public QTableView
        {
        public:
            using QTableView::QTableView;
        protected:
            void paintEvent(QPaintEvent* Event) override
            {
                QTableView::paintEvent(Event);
                const auto Rect = visualRect(currentIndex());
                if (!hasFocus() || !isActiveWindow() || !Rect.isValid()) return;
                QPainter Painter(viewport());
                paintRowFocus(this, &Painter, Rect);
            }
            void currentChanged(const QModelIndex& Current, const QModelIndex& Previous) override
            {
                QTableView::currentChanged(Current, Previous);
                for (const auto& Index : {Current, Previous})
                {
                    const auto Rect = visualRect(Index);
                    if (Rect.isValid()) viewport()->update(0, Rect.y(), viewport()->width(), Rect.height());
                }
            }
        };
        QString statusName(const QString& Status)
        {
            static const QMap<QString, QString> labels{{"Equivalent", QObject::tr("내용 동일 · 인코딩/BOM 또는 줄 끝 차이")}, {"Pending", QObject::tr("비교 대기")}, {"Error", QObject::tr("비교 불가")}, {"Equal", QObject::tr("동일")}, {"Different", QObject::tr("다름")},
                {"LeftOnly", QObject::tr("왼쪽만 존재")}, {"RightOnly", QObject::tr("오른쪽만 존재")},
                {"TypeConflict", QObject::tr("파일/폴더 충돌")}, {"NameDifferent", QObject::tr("이름 다름")},
                {"LeftChanged", QObject::tr("왼쪽 수정")}, {"RightChanged", QObject::tr("오른쪽 수정")},
                {"LeftAdded", QObject::tr("왼쪽 추가")}, {"RightAdded", QObject::tr("오른쪽 추가")},
                {"LeftDeleted", QObject::tr("왼쪽 삭제")}, {"RightDeleted", QObject::tr("오른쪽 삭제")},
                {"BothDeleted", QObject::tr("양쪽 삭제")}, {"BothSame", QObject::tr("양쪽 동일 변경")}, {"Conflict", QObject::tr("충돌")}, {"MirrorExtra", QObject::tr("출력에만 존재")}};
            return labels.value(Status, Status);
        }
        const QStringList sideKeys{"left", "right", "base"};
        QString mutationError(const QString& Code)
        {
            if (Code == "DirectoryRenameInvalidName" || Code == "InvalidDirectoryPath") return QObject::tr("Windows에서 사용할 수 있는 파일 이름을 입력하세요.");
            if (Code == "DirectoryRenameDestinationExists") return QObject::tr("새 이름과 같은 항목이 이미 있습니다.");
            if (Code == "DirectorySourceChanged") return QObject::tr("비교한 뒤 항목이 변경되었습니다. 다시 비교하세요.");
            if (Code == "ReparseDirectoryUnsupported") return QObject::tr("대상에 링크 또는 정션이 포함되어 있습니다.");
            return hc::ui::ErrorText(Code);
        }
        QString rootPath(const Request& Input, int Side) { return Side == 0 ? Input.file1_ : Side == 1 ? Input.file2_ : Input.file3_; }
        bool file(const QJsonObject& Entry) { return Entry["present"].toBool() && !Entry["directory"].toBool() && !Entry["reparse"].toBool(); }
        bool openable(const QJsonObject& Item)
        {
            bool any = false; for (const auto& key : sideKeys) { const auto entry = Item[key].toObject(); if (entry["reparse"].toBool() || entry["directory"].toBool()) return false; any |= file(entry); }
            return Item["status"] != "Error" && any;
        }
    }
    bool DirectoryEntryMatches(const QJsonObject& Entry, const QString& Query, int Status)
    {
        const auto status = Entry["status"].toString();
        return Entry["path"].toString().contains(Query, Qt::CaseInsensitive) &&
            (Status == 0 || (Status == 1 && DirectoryConfirmedDifference(status)) || (Status == 2 && (status == "Conflict" || status == "TypeConflict")) || (Status == 3 && status == "Error") || (Status == 4 && status == "Pending"));
    }
    bool DirectoryEntryMatches(const DirectoryRow& Entry, const QString& Query, int Status)
    {
        const auto status = Entry.Status();
        return Entry.path_.contains(Query, Qt::CaseInsensitive) &&
            (Status == 0 || (Status == 1 && DirectoryConfirmedDifference(status)) || (Status == 2 && (status == "Conflict" || status == "TypeConflict")) || (Status == 3 && status == "Error") || (Status == 4 && status == "Pending"));
    }
    QString DirectoryStatusName(const QString& Status) { return statusName(Status); }
    void DirectoryModel::SetEntries(DirectoryEntries Entries) { beginResetModel(); entries_ = std::move(Entries); endResetModel(); }
    int DirectoryModel::rowCount(const QModelIndex& Parent) const { return Parent.isValid() ? 0 : int(entries_.size()); }
    int DirectoryModel::columnCount(const QModelIndex& Parent) const { return Parent.isValid() ? 0 : 5; }
    QJsonObject DirectoryModel::Entry(int Row) const { return Row >= 0 && Row < entries_.size() ? entries_[Row].toObject() : QJsonObject{}; }
    QVariant DirectoryModel::data(const QModelIndex& Index, int Role) const
    {
        if (!Index.isValid() || Index.row() < 0 || Index.row() >= rowCount() || Index.column() < 0 || Index.column() >= columnCount()) return {};
        const auto& row = entries_.at(Index.row());
        if (Role == Qt::UserRole) return row.toObject();
        if (Role == DirectoryTreeModel::MutableSidesRole) return DirectoryMutableSides(row);
        if (Role == Qt::ForegroundRole)
        {
            if (Index.column() < 2 || row.sides_[Index.column() - 2].present_ || row.Status() == "Error" || row.Status() == "Pending") return {};
            return QVariant::fromValue(QBrush(fm::style::ThemeManager::instance().colors()[fm::style::Token::Danger]));
        }
        if (property("metadata").toBool() && row.Status() == "Equal" && !row.sides_[0].directory_ &&
            ((Index.column() == 1 && (Role == Qt::DisplayRole || Role == Qt::AccessibleTextRole)) || Role == Qt::ToolTipRole))
            return tr("크기·시각 일치 / 내용 미확인");
        if (Role == Qt::ToolTipRole)
            return QDir::toNativeSeparators(row.path_) + '\n' + statusName(row.Status()) + '\n' +
                tr("LEFT↔RIGHT: %1 · LEFT↔BASE: %2 · RIGHT↔BASE: %3").arg(row.Status(1), row.Status(2), row.Status(3)) + '\n' + QString::fromUtf8(QJsonDocument(row.errors_).toJson(QJsonDocument::Compact));
        if (Role != Qt::DisplayRole && Role != Qt::AccessibleTextRole) return {};
        if (Index.column() == 0) return QDir::toNativeSeparators(row.path_);
        if (Index.column() == 1) return statusName(row.Status());
        const auto& side = row.sides_[Index.column() - 2];
        if (!side.present_) return row.Status() == "Error" ? tr("확인 불가") : tr("없음");
        return side.reparse_ ? tr("링크(읽기 전용)") : side.directory_ ? tr("폴더") : tr("%1 B").arg(QLocale().toString(qulonglong(side.size_)));
    }
    QVariant DirectoryModel::headerData(int Section, Qt::Orientation Orientation, int Role) const
    {
        if (Role != Qt::DisplayRole) return {};
        if (Orientation == Qt::Vertical) return Section + 1;
        return Section >= 0 && Section < 5 ? QStringList{tr("경로"), tr("상태"), "LEFT", "RIGHT", property("independentThird").toBool() ? "FILE 3" : "BASE"}[Section] : QVariant{};
    }
    void DirectoryFilter::SetQuery(QString Query, int Status)
    { beginFilterChange(); query_ = QDir::fromNativeSeparators(Query); status_ = Status; endFilterChange(Direction::Rows); }
    bool DirectoryFilter::filterAcceptsRow(int Row, const QModelIndex& Parent) const
    {
        Q_UNUSED(Parent);
        return static_cast<const DirectoryModel*>(sourceModel())->Matches(Row, query_, status_);
    }
    DirectoryView::DirectoryView(QWidget* Parent) : QWidget(Parent)
    {
        setObjectName("directoryView"); auto* box = new QVBoxLayout(this);
        roots_ = new QLabel(this); roots_->setTextFormat(Qt::PlainText); roots_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        roots_->setWordWrap(true); box->addWidget(roots_);
        auto* searchRow = new QHBoxLayout(); auto* query = new QLineEdit(this); query->setObjectName("directoryQuery");
        query->setPlaceholderText(tr("경로에서 찾기")); query->setAccessibleName(tr("디렉터리 경로 검색")); query->setClearButtonEnabled(true);
        auto* status = new QComboBox(this); status->setObjectName("directoryStatusFilter"); status->setAccessibleName(tr("디렉터리 상태 필터"));
        status->addItems({tr("모든 항목"), tr("차이만"), tr("충돌만"), tr("비교 불가만"), tr("미확인만")});
        openButton_ = new QPushButton(tr("파일 비교 열기"), this); openButton_->setObjectName("directoryOpenFile");
        openButton_->setToolTip(tr("반대편 파일을 Ctrl+클릭하면 다른 행의 파일과 비교합니다. 일반 선택에서 한쪽만 있으면 빈 문서와 비교하고 저장 시 새 파일을 만듭니다."));
        clearPicksKey_ = new QShortcut(QKeySequence(hc::defaults::compare::AuxiliaryShortcut("directory.clearPicks")), this);
        clearPicksKey_->setContext(Qt::WidgetWithChildrenShortcut);
        clearPicksKey_->setEnabled(false);
        connect(clearPicksKey_, &QShortcut::activated, this, &DirectoryView::clearPicks);
        connect(clearPicksKey_, &QShortcut::activatedAmbiguously, this, &DirectoryView::clearPicks);
        auto* merge = new QPushButton(tr("병합 계획…"), this); merge->setObjectName("directoryMergePlan");
        connect(merge, &QPushButton::clicked, this, [this] {
            auto* dialog = new DirectoryMergeDialog(request_, comparison_, this); dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->show();
        });
        searchRow->addWidget(merge);
        pair_ = new QComboBox(this); pair_->setObjectName("directoryPairSelector"); pair_->addItems({"FILE 1 ↔ FILE 2", "FILE 1 ↔ FILE 3", "FILE 2 ↔ FILE 3"}); pair_->setToolTip(tr("독립 3폴더에서 파일 열기·병합 계획·선택 복사에 사용할 두 폴더")); pair_->hide(); searchRow->addWidget(pair_);
        connect(pair_, &QComboBox::currentIndexChanged, this, [this](int Index) { request_.directoryPair_ = Index == 1 ? std::array{0, 2} : Index == 2 ? std::array{1, 2} : std::array{0, 1}; clearPicks(); updateSelection(); });
        for (int source = 0; source < 2; ++source)
        {
            auto* transfer = new QPushButton(source == 0 ? tr("선택 →") : tr("← 선택"), this);
            transfer->setObjectName(source == 0 ? "directoryCopyRight" : "directoryCopyLeft");
            transfer->setToolTip(source == 0 ? tr("선택한 왼쪽 항목을 오른쪽 폴더로 복사하는 계획 검토") : tr("선택한 오른쪽 항목을 왼쪽 폴더로 복사하는 계획 검토"));
            transfer->setEnabled(false); searchRow->addWidget(transfer);
            connect(transfer, &QPushButton::clicked, this, [this, source] {
                if (!canMutate()) return;
                const auto Side = request_.file3_.isEmpty() ? source : request_.directoryPair_[source];
                QStringList Paths;
                for (const auto& Item : selectedItems(Side)) Paths.append(Item["path"].toString());
                if (Paths.isEmpty()) return;
                auto* dialog = new DirectoryMergeDialog(request_, comparison_, this); dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->statusChanged_ = [this](int Code) { if (Code == 0 && levelChanged_) QTimer::singleShot(0, this, [this] { if (levelChanged_) levelChanged_(request_.directory_.level_); }); };
                dialog->show(); dialog->PrepareTransfers(source, Paths);
            });
        }
        auto* rename = new QToolButton(this); rename->setText(tr("파일 작업")); rename->setPopupMode(QToolButton::InstantPopup);
        rename->setObjectName("directoryRenameMenu"); rename->setAccessibleName(tr("선택 항목 파일 작업")); auto* menu = new QMenu(rename); rename->setMenu(menu);
        for (int side = 0; side < 3; ++side)
        {
            auto* action = renameActions_[side] = menu->addAction(side == 0 ? tr("왼쪽 이름 변경…") : side == 1 ? tr("오른쪽 이름 변경…") : tr("FILE 3 이름 변경…"), this, [this, side] { promptRename(side); });
            action->setObjectName(side == 0 ? "directoryRenameLeft" : side == 1 ? "directoryRenameRight" : "directoryRenameThird");
            deleteActions_[side] = menu->addAction(side == 0 ? tr("왼쪽 삭제…") : side == 1 ? tr("오른쪽 삭제…") : tr("FILE 3 삭제…"), this, [this, side] { promptDelete(side); });
            deleteActions_[side]->setObjectName(side == 0 ? "directoryDeleteLeft" : side == 1 ? "directoryDeleteRight" : "directoryDeleteThird");
        }
        searchRow->addWidget(rename);
        connect(&mutationWatcher_, &QFutureWatcher<Result>::finished, this, [this] {
            working_ = false; mutation_ = mutationWatcher_.result(); setEnabled(true);
            const bool Changed = mutation_.commit_ == "Committed" || mutation_.commit_ == "Partial";
            if (Changed) comparison_.directoryComplete_ = false;
            mutationNotice_ = mutation_.error_.isEmpty() ? tr("%1 완료").arg(mutationLabel_)
                : (Changed ? tr("%1 일부 완료 · %2") : tr("%1 중단 · %2")).arg(mutationLabel_, mutationError(mutation_.error_));
            updateSelection();
            if (Changed && levelChanged_) levelChanged_(request_.directory_.level_);
            if (activityChanged_) activityChanged_();
        });
        viewMode_ = new QComboBox(this); viewMode_->setObjectName("directoryViewMode");
        viewMode_->setAccessibleName(tr("디렉터리 표시 방식")); viewMode_->addItems({tr("좌우 폴더 트리"), tr("경로 목록")});
        searchRow->addWidget(viewMode_);
        auto* level = new QComboBox(this); level->setObjectName("directoryComparisonLevel"); level->setAccessibleName(tr("디렉터리 비교 기준"));
        level->addItem(tr("텍스트 내용"), "text"); level->addItem(tr("바이트"), "bytes"); level->addItem(tr("크기·시각"), "metadata");
        level->setToolTip(tr("기준을 변경하면 다시 비교합니다. 텍스트 기준은 인코딩/BOM만 다른 파일을 내용 동일로 판정합니다."));
        priority_ = new QPushButton(tr("먼저 비교"), this);
        priority_->setObjectName("directoryPrioritize"); priority_->hide();
        priority_->setToolTip(tr("선택한 파일이나 폴더 아래 항목을 먼저 비교합니다."));
        connect(priority_, &QPushButton::clicked, this, [this] {
            if (!streaming_ || !request_.directoryProgress_) return;
            const auto Path = currentEntry()["path"].toString();
            if (Path.isEmpty()) return;
            request_.directoryProgress_->Prioritize(Path);
            priority_->setText(tr("우선 요청됨"));
        });
        searchRow->addWidget(priority_);
        auto* Rule = new QPushButton(tr("접미사 짝짓기"), this); Rule->setObjectName("directorySuffix");
        searchRow->addWidget(Rule);
        connect(Rule, &QPushButton::clicked, this, [this] {
            if (Busy() || !treeMode_ || streaming_) { summary_->setText(tr("비교가 끝난 트리에서 왼쪽 파일을 선택하세요.")); return; }
            const auto [First, Second] = request_.directoryPair_;
            const auto From = treeFilter_->mapToSource(trees_[First]->currentIndex().siblingAtColumn(0));
            const auto Path = pickedPath(First, From);
            if (Path.isEmpty()) { summary_->setText(tr("첫 번째 패널의 파일을 선택하세요.")); return; }
            bool Ok = false;
            const auto Rule = QInputDialog::getText(this, tr("반복 짝짓기"), tr("같은 폴더 내 파일 접미사 규칙 (예: .old=.new)"),
                QLineEdit::Normal, property("suffixPair").toString(), &Ok);
            if (!Ok) return;
            const auto Parts = Rule.split('=');
            if (Parts.size() != 2 || Parts[0].isEmpty() || Parts[1].isEmpty() || Rule.contains('/') || Rule.contains('\\') ||
                !Path.endsWith(Parts[0], Qt::CaseInsensitive) || Parts[0].size() >= QFileInfo(Path).fileName().size()) {
                summary_->setText(tr("선택 파일과 접미사 규칙을 확인하세요.")); return;
            }
            const auto To = treeModel_->ForPath(Path.chopped(Parts[0].size()) + Parts[1]);
            if (pickedPath(Second, To).isEmpty() || !treeFilter_->mapFromSource(To).isValid()) {
                summary_->setText(tr("표시된 결과에 대응 파일이 없습니다.")); return;
            }
            setProperty("suffixPair", Rule);
            pickFile(First, treeFilter_->mapFromSource(From)); pickFile(Second, treeFilter_->mapFromSource(To));
        });
        searchRow->addWidget(level);
        auto* Verify = new QPushButton(tr("내용 확인"), this);
        Verify->setObjectName("directoryVerify"); Verify->hide(); searchRow->addWidget(Verify);
        connect(Verify, &QPushButton::clicked, this, [level] { level->setCurrentIndex(level->findData("bytes")); });
        connect(level, &QComboBox::currentIndexChanged, this, [this, level] { if (!streaming_ && levelChanged_) {
            RememberPosition();
            levelChanged_(level->currentData().toString());
        } });
        searchRow->addWidget(query, 1); searchRow->addWidget(status); searchRow->addWidget(openButton_); box->addLayout(searchRow);
        model_ = new DirectoryModel(this); model_->setObjectName("directoryModel"); filter_ = new DirectoryFilter(this); filter_->setSourceModel(model_);
        filter_->setSortCaseSensitivity(Qt::CaseInsensitive);
        table_ = new DirectoryTable(this); table_->setObjectName("directoryTable"); table_->setAccessibleName(tr("디렉터리 비교 결과"));
        table_->setModel(filter_); table_->setSelectionBehavior(QAbstractItemView::SelectRows); table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        table_->setItemDelegate(new DirectoryItemDelegate(table_));
        installFileCommands(table_, -1);
        table_->setAlternatingRowColors(true); table_->setSortingEnabled(true); table_->sortByColumn(0, Qt::AscendingOrder);
        table_->verticalHeader()->setVisible(false); table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int column = 1; column < 5; ++column) table_->setColumnWidth(column, 140);
        box->addWidget(table_, 1); table_->hide();
        treeModel_ = new DirectoryTreeModel(this); treeModel_->setObjectName("directoryTreeModel");
        treeFilter_ = new DirectoryTreeFilter(this); treeFilter_->setSourceModel(treeModel_);
        treeBox_ = new QSplitter(Qt::Horizontal, this); treeBox_->setObjectName("directoryTreeSplitter"); treeBox_->setChildrenCollapsible(false);
        for (int side = 0; side < 3; ++side)
        {
            auto* pane = new QWidget(treeBox_); auto* column = new QVBoxLayout(pane); column->setContentsMargins(0, 0, 0, 0);
            auto* label = new hc::qt::ElidedLabel(pane); label->SetElideMode(Qt::ElideMiddle); treeRoots_[side] = label; label->setTextFormat(Qt::PlainText);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            label->setMinimumWidth(0); label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            auto *Heading = new QHBoxLayout;
            auto *Dot = remoteDots_[side] = new QLabel(pane);
            Dot->setObjectName("compareConnectionDot");
            Dot->hide();
            Heading->addWidget(label, 1);
            Heading->addWidget(Dot);
            auto *State = remoteStates_[side] = new QLabel(pane);
            State->hide();
            Heading->addWidget(State);
            Heading->setSpacing(8);
            Heading->setContentsMargins(0, 0, 0, 0);
            column->addLayout(Heading);
            auto* tree = new DirectoryPaneTree(pane); trees_[side] = tree;
            tree->pick_ = [this, side](const QModelIndex& Index) { pickFile(side, Index); };
            tree->reset_ = [this, tree] {
                if (!picking_) return;
                // Align the other panels to the clicked viewport before Qt
                // interprets the click. The row under the pointer must stay put.
                const int Scroll = tree->verticalScrollBar()->value();
                clearPicks();
                for (int Other = 0; Other < activeSides(); ++Other)
                    if (trees_[Other] != tree) trees_[Other]->verticalScrollBar()->setValue(Scroll);
            };
            tree->setToolTip(tr("클릭하면 양쪽 같은 행을 선택합니다. Ctrl+클릭하면 이 패널의 파일만 선택합니다."));
            tree->setObjectName(side == 0 ? "directoryLeftTree" : side == 1 ? "directoryRightTree" : "directoryThirdTree");
            tree->setAccessibleName(side == 0 ? tr("왼쪽 폴더 트리") : side == 1 ? tr("오른쪽 폴더 트리") : tr("FILE 3 폴더 트리")); tree->setModel(treeFilter_);
            installFileCommands(tree, side);
            tree->setUniformRowHeights(true); tree->setItemDelegate(new DirectoryItemDelegate(tree));
            tree->setSelectionMode(QAbstractItemView::ExtendedSelection); tree->setSelectionBehavior(QAbstractItemView::SelectRows);
            tree->setEditTriggers(QAbstractItemView::NoEditTriggers); tree->setAlternatingRowColors(true);
            tree->setExpandsOnDoubleClick(false);
            tree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
            tree->setTreePosition(side * 3); tree->header()->setStretchLastSection(false);
            for (int i = 0; i < treeModel_->columnCount(); ++i) tree->setColumnHidden(i, i / 3 != side);
            tree->header()->setSectionResizeMode(side * 3, QHeaderView::Stretch);
            tree->setColumnWidth(side * 3 + 1, 140); tree->setColumnWidth(side * 3 + 2, 100);
            column->addWidget(tree, 1);
            if (side == 2) pane->hide();
            connect(tree, &QTreeView::activated, this, [this, side](const QModelIndex& Index) {
                if (picking_ && treeFilter_->mapToSource(Index.siblingAtColumn(0)) != picks_[side]) return;
                OpenCurrent();
            });
            connect(tree, &QTreeView::doubleClicked, this, [this, tree](const QModelIndex& Index) {
                const auto branch = Index.siblingAtColumn(0);
                if (branch.isValid() && treeFilter_->hasChildren(branch)) tree->setExpanded(branch, !tree->isExpanded(branch));
            });
        }
        for (int side = 0; side < 3; ++side)
        {
            auto* tree = trees_[side];
            const auto expansion = [this, tree](const QModelIndex& Index, bool Expanded) {
                if (syncing_) return;
                const auto path = Index.data(DirectoryTreeModel::PathRole).toString();
                if (Expanded)
                {
                    expandedPaths_.insert(path);
                    if (streaming_ && !filtering_ && request_.directoryProgress_) request_.directoryProgress_->Prioritize(path);
                }
                else expandedPaths_.remove(path);
                QScopedValueRollback guard(syncing_, true); for (int other = 0; other < activeSides(); ++other) if (trees_[other] != tree) trees_[other]->setExpanded(Index, Expanded);
            };
            connect(tree, &QTreeView::expanded, this, [expansion](const QModelIndex& Index) { expansion(Index, true); });
            connect(tree, &QTreeView::collapsed, this, [expansion](const QModelIndex& Index) { expansion(Index, false); });
            connect(tree->verticalScrollBar(), &QScrollBar::valueChanged, this, [this, tree](int Value) { if (syncing_ || picking_) return; QScopedValueRollback guard(syncing_, true); for (int other = 0; other < activeSides(); ++other) if (trees_[other] != tree) trees_[other]->verticalScrollBar()->setValue(Value); });
            connect(tree->selectionModel(), &QItemSelectionModel::currentChanged, this, [this, side](const QModelIndex& Index) {
                if (syncing_ || picking_) return;
                { QScopedValueRollback guard(syncing_, true); for (int other = 0; other < activeSides(); ++other) if (other != side)
                    trees_[other]->selectionModel()->setCurrentIndex(Index.siblingAtColumn(other * 3), QItemSelectionModel::NoUpdate); }
                updateSelection();
            });
            connect(tree->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this, side](const QItemSelection& Selected, const QItemSelection& Deselected) {
                if (syncing_) return;
                if (picking_) {
                    if (!Selected.isEmpty()) {
                        picks_[side] = treeFilter_->mapToSource(QModelIndex(Selected.first().topLeft()).siblingAtColumn(0));
                    }
                    updatePicks();
                    return;
                }
                {
                    QScopedValueRollback Guard(syncing_, true);
                    for (int Other = 0; Other < activeSides(); ++Other) if (Other != side) {
                        auto* Selection = trees_[Other]->selectionModel();
                        Selection->select(Deselected, QItemSelectionModel::Deselect | QItemSelectionModel::Rows);
                        Selection->select(Selected, QItemSelectionModel::Select | QItemSelectionModel::Rows);
                    }
                }
                updateSelection();
            });
        }
        // The trees share expansion and scrolling. Coalesce fast wheel
        // events and send only paths, never model indexes, to the worker.
        auto* Viewport = new QTimer(this);
        Viewport->setSingleShot(true); Viewport->setInterval(70);
        connect(trees_[0]->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this, Viewport] { if (streaming_) Viewport->start(); });
        connect(Viewport, &QTimer::timeout, this, [this] {
            if (!streaming_ || !request_.directoryProgress_) return;
            auto* Tree = trees_[0];
            QStringList Paths;
            for (auto At = Tree->indexAt(QPoint(2, 2)); At.isValid() && Paths.size() < 64; At = Tree->indexBelow(At)) {
                if (Tree->visualRect(At).top() >= Tree->viewport()->height()) break;
                Paths.append(At.data(DirectoryTreeModel::PathRole).toString());
            }
            request_.directoryProgress_->SetVisible(std::move(Paths));
        });
        connect(viewMode_, &QComboBox::currentIndexChanged, this, [this](int Index) { switchView(Index == 0); });
        box->addWidget(treeBox_, 1); summary_ = new hc::qt::ElidedLabel(this); summary_->setTextFormat(Qt::PlainText);
        auto *Status = new QHBoxLayout;
        Status->setSpacing(16);
        summary_->setMinimumWidth(0);
        summary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        Status->addWidget(summary_, 1);
        remoteStats_ = new QLabel(this);
        remoteStats_->setObjectName("compareRemoteStats");
        remoteStats_->hide();
        Status->addWidget(remoteStats_);
        box->addLayout(Status);
        const auto change = [this, query, status] {
            const bool Filtering = !query->text().isEmpty() || status->currentIndex();
            if (Filtering && !filtering_ && treeMode_ && !picking_) {
                savedPath_ = currentEntry()["path"].toString();
                savedExpansion_ = expandedPaths_;
                savedScroll_ = trees_[0]->verticalScrollBar()->value();
                savedSelection_.clear();
                for (const auto& Row : trees_[0]->selectionModel()->selectedRows())
                    savedSelection_.append(Row.data(DirectoryTreeModel::PathRole).toString());
            }
            const bool Restore = !Filtering && filtering_ && treeMode_ && !picking_;
            filtering_ = Filtering;
            filter_->SetQuery(query->text(), status->currentIndex()); treeFilter_->SetQuery(query->text(), status->currentIndex());
            if ((!query->text().isEmpty() || status->currentIndex()) && treeModel_->VisibleEntries() <= 2000)
                for (int side = 0; side < activeSides(); ++side) trees_[side]->expandAll();
            if (picking_) restorePicks();
            if (Restore) {
                for (const auto& Path : expandedPaths_ - savedExpansion_)
                    trees_[0]->collapse(treeFilter_->mapFromSource(treeModel_->ForPath(Path)));
                for (const auto& Path : savedExpansion_)
                    trees_[0]->expand(treeFilter_->mapFromSource(treeModel_->ForPath(Path)));
                selectTree(treeFilter_->mapFromSource(treeModel_->ForPath(savedPath_)));
                if (!savedSelection_.isEmpty()) {
                    QItemSelection Selection;
                    for (const auto& Path : savedSelection_) {
                        const auto Index = treeFilter_->mapFromSource(treeModel_->ForPath(Path));
                        if (Index.isValid()) Selection.select(Index, Index);
                    }
                    trees_[0]->selectionModel()->select(Selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
                }
                trees_[0]->verticalScrollBar()->setValue(savedScroll_);
            }
            updateSelection();
        };
        auto* Delay = new QTimer(this);
        Delay->setSingleShot(true); Delay->setInterval(90);
        connect(Delay, &QTimer::timeout, this, change);
        connect(query, &QLineEdit::textEdited, this, [this, Delay] {
            if (treeModel_->Entries().size() > 10000) Delay->start();
        });
        connect(query, &QLineEdit::textChanged, this, [Delay, change](const QString& Text) {
            if (Text.isEmpty()) Delay->stop();
            if (!Delay->isActive()) change();
        });
        connect(status, &QComboBox::currentIndexChanged, this, [Delay, change] { Delay->stop(); change(); });
        connect(table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { updateSelection(); });
        connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] { updateSelection(); });
        connect(table_, &QTableView::doubleClicked, this, [this] { OpenCurrent(); });
        connect(openButton_, &QPushButton::clicked, this, [this] { OpenCurrent(); });
        updateSelection();
    }
    DirectoryView::~DirectoryView() { Cancel(); mutationWatcher_.waitForFinished(); }
    int DirectoryView::Differences() const { return treeModel_->Differences(); }
    int DirectoryView::Conflicts() const { return treeModel_->Conflicts(); }
    bool DirectoryView::canMutate() const
    { return !picking_ && !Busy() && !streaming_ && comparison_.directoryComplete_ && !request_.readOnlyInputs_; }
    int DirectoryView::selectedSides() const
    {
        const auto* Selection = treeMode_ ? trees_[0]->selectionModel() : table_->selectionModel();
        const int All = (1 << activeSides()) - 1;
        int Sides = 0;
        for (const auto& Range : Selection->selection())
            for (int Row = Range.top(); Row <= Range.bottom(); ++Row)
            {
                Sides |= Range.topLeft().sibling(Row, Range.left()).data(DirectoryTreeModel::MutableSidesRole).toInt();
                if ((Sides & All) == All) return Sides;
            }
        return Sides;
    }
    QList<QJsonObject> DirectoryView::selectedItems(int Side) const
    {
        QList<QJsonObject> Items;
        if (Side < 0 || Side >= activeSides()) return Items;
        const auto* Selection = treeMode_ ? trees_[Side]->selectionModel() : table_->selectionModel();
        for (const auto& Index : Selection->selectedRows(treeMode_ ? Side * 3 : 0))
        {
            if (Index.data(DirectoryTreeModel::MutableSidesRole).toInt() & (1 << Side))
                Items.push_back(Index.data(Qt::UserRole).toJsonObject());
        }
        return Items;
    }
    void DirectoryView::installFileCommands(QAbstractItemView* View, int Side)
    {
        const auto Target = [this, View, Side] {
            if (Side >= 0) return Side;
            const auto Column = View->currentIndex().column();
            return Column == 4 && activeSides() == 2 ? -1 : std::max(0, Column - 2);
        };
        auto* RenameKey = new QShortcut(QKeySequence{}, View);
        RenameKey->setContext(Qt::WidgetWithChildrenShortcut);
        BindCompareCommand(RenameKey, "directory.rename");
        connect(RenameKey, &QShortcut::activated, this, [this, Target] { promptRename(Target()); });
        auto* DeleteKey = new QShortcut(hc::defaults::compare::DirectoryDelete, View);
        DeleteKey->setContext(Qt::WidgetWithChildrenShortcut);
        connect(DeleteKey, &QShortcut::activated, this, [this, Target] { promptDelete(Target()); });
        View->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(View, &QWidget::customContextMenuRequested, this, [this, View, Side](const QPoint& Point) {
            const auto Index = View->indexAt(Point);
            if (!Index.isValid()) return;
            if (!View->selectionModel()->isSelected(Index)) View->setCurrentIndex(Index);
            QMenu Menu(View);
            if (Side >= 0 && picking_) {
                auto* Compare = Menu.addAction(tr("선택 파일 비교"), this, &DirectoryView::OpenCurrent);
                Compare->setEnabled(openButton_->isEnabled());
                Menu.addAction(tr("개별 선택 해제"), this, &DirectoryView::clearPicks);
                Menu.addSeparator();
            }
            if (Side >= 0) Menu.addActions({renameActions_[Side], deleteActions_[Side]});
            else for (int I = 0; I < activeSides(); ++I) Menu.addActions({renameActions_[I], deleteActions_[I]});
            Menu.exec(View->viewport()->mapToGlobal(Point));
        });
    }
    void DirectoryView::promptRename(int Side)
    {
        if (!canMutate()) return;
        const auto Items = selectedItems(Side);
        if (Items.isEmpty()) return;
        const auto Title = Side == 0 ? tr("왼쪽 이름 변경") : Side == 1 ? tr("오른쪽 이름 변경") : tr("FILE 3 이름 변경");
        const auto PathOf = [Side](const QJsonObject& Item) { return Item[sideKeys[Side]].toObject()["path"].toString(Item["path"].toString()); };
        if (Items.size() == 1)
        {
            bool Accepted = false;
            const auto Name = hc::ui::InputDialog::getText(this, Title, tr("새 이름"), QLineEdit::Normal, QFileInfo(PathOf(Items.front())).fileName(), &Accepted);
            if (Accepted) renameItems(Side, {{Items.front()["path"].toString(), Name}});
            return;
        }
        QDialog Dialog(this);
        Dialog.setObjectName("directoryBatchRename");
        Dialog.setWindowTitle(Title);
        auto* Layout = new QVBoxLayout(&Dialog);
        auto* Names = new QTableWidget(Items.size(), 2, &Dialog);
        Names->setObjectName("directoryBatchRenameNames");
        Names->setHorizontalHeaderLabels({tr("현재 경로"), tr("새 이름")});
        Names->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        for (int Row = 0; Row < Items.size(); ++Row)
        {
            const auto Path = PathOf(Items[Row]);
            auto* Original = new QTableWidgetItem(QDir::toNativeSeparators(Path));
            Original->setFlags(Original->flags() & ~Qt::ItemIsEditable);
            Names->setItem(Row, 0, Original);
            Names->setItem(Row, 1, new QTableWidgetItem(QFileInfo(Path).fileName()));
        }
        Layout->addWidget(Names);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &Dialog);
        Buttons->button(QDialogButtonBox::Ok)->setText(tr("이름 변경"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소"));
        connect(Buttons, &QDialogButtonBox::accepted, &Dialog, &QDialog::accept);
        connect(Buttons, &QDialogButtonBox::rejected, &Dialog, &QDialog::reject);
        Layout->addWidget(Buttons);
        hc::ui::ApplyDialogFrame(&Dialog, Buttons, {Title});
        Dialog.resize(700, 420);
        if (Dialog.exec() != QDialog::Accepted) return;
        QList<std::pair<QString, QString>> Changes;
        for (int Row = 0; Row < Items.size(); ++Row) Changes.push_back({Items[Row]["path"].toString(), Names->item(Row, 1)->text()});
        renameItems(Side, std::move(Changes));
    }
    void DirectoryView::RenameCurrent(int Side, const QString& Name)
    {
        const auto Path = currentEntry()["path"].toString();
        if (!Path.isEmpty()) renameItems(Side, {{Path, Name}});
    }
    void DirectoryView::renameItems(int Side, QList<std::pair<QString, QString>> Names)
    {
        if (!canMutate() || Side < 0 || Side >= activeSides()) return;
        startMutation(tr("이름 변경"), [Input = request_, Comparison = comparison_, Side, Names = std::move(Names)](const Budget& Limits) {
            return RenameDirectoryEntries(Input, Comparison, Side, Names, Limits);
        });
    }
    void DirectoryView::promptDelete(int Side)
    {
        if (!canMutate()) return;
        const auto Items = selectedItems(Side);
        if (Items.isEmpty()) return;
        QStringList Paths, DisplayPaths;
        for (const auto& Item : Items)
        {
            const auto Path = Item["path"].toString();
            Paths.append(Path);
            DisplayPaths.append(QDir::toNativeSeparators(Item[sideKeys[Side]].toObject()["path"].toString(Path)));
        }
        const auto Root = CompareDisplay(rootPath(request_, Side));
        hc::ui::MessageDialog Confirm(QMessageBox::Warning, tr("선택 항목 삭제"),
            tr("%1에서 선택한 %2개 항목을 삭제합니다. 선택한 폴더는 비교 필터와 관계없이 모든 하위 항목을 포함합니다.\n\n영구 삭제한 항목은 휴지통에 남지 않습니다.").arg(Root).arg(Items.size()),
            QMessageBox::Cancel, this);
        Confirm.setObjectName("directoryDeleteConfirmation");
        Confirm.setTextFormat(Qt::PlainText);
        Confirm.setDetailedText(DisplayPaths.join('\n'));
        auto* RecycleButton = Confirm.addButton(tr("휴지통으로 이동"), QMessageBox::AcceptRole);
        RecycleButton->setEnabled(!QDir::fromNativeSeparators(Root).startsWith("//"));
        auto* RemoveButton = Confirm.addButton(tr("영구 삭제"), QMessageBox::DestructiveRole);
        RemoveButton->setObjectName("directoryConfirmPermanentDelete");
        Confirm.TranslateStandardButtons();
        Confirm.setDefaultButton(QMessageBox::Cancel);
        Confirm.exec();
        if (Confirm.clickedButton() != RecycleButton && Confirm.clickedButton() != RemoveButton) return;
        if (!canMutate()) return;
        const bool Recycle = Confirm.clickedButton() == RecycleButton;
        startMutation(Recycle ? tr("휴지통으로 이동") : tr("영구 삭제"), [Input = request_, Comparison = comparison_, Side, Paths = std::move(Paths), Recycle](const Budget& Limits) {
            return DeleteDirectoryEntries(Input, Comparison, Side, Paths, Recycle, Limits);
        });
    }
    void DirectoryView::startMutation(const QString& Label, std::function<Result(const Budget&)> Work)
    {
        canceled_->store(false);
        working_ = true;
        mutationLabel_ = Label;
        mutationNotice_.clear();
        setEnabled(false);
        summary_->setText(tr("%1 중…").arg(Label));
        mutationWatcher_.setFuture(QtConcurrent::run([Cancel = canceled_, Timeout = request_.timeoutMs_, Work = std::move(Work)] {
            try {
                Budget Limits;
                Limits.canceled_ = Cancel.get();
                Limits.deadline_ = Timeout == 0 ? std::chrono::steady_clock::time_point::max() : std::chrono::steady_clock::now() + std::chrono::milliseconds(Timeout);
                return Work(Limits);
            }
            catch (const Failure& error) { Result result; result.error_ = QString::fromStdString(error.code_); return result; }
            catch (const std::exception& error) { Result result; result.error_ = QString::fromUtf8(error.what()); return result; }
        }));
        if (activityChanged_) activityChanged_();
    }
    static QString remoteNotice(const Request &Input, const DirectoryEntries &Entries)
    {
        QStringList Notes;
        auto Count = std::count_if(Entries.cbegin(), Entries.cend(), [](const auto &Row) { return Row.lineEndingsOnly_; });
        if (Count) Notes << DirectoryView::tr("줄 끝만 다른 파일 %1개는 같은 것으로 셉니다").arg(Count);
        const bool Left = Input.file1_.startsWith("sftp:"), Right = Input.file2_.startsWith("sftp:");
        if (Left || Right) {
            QMap<QString, QString> First;
            QString Example;
            int Pairs = 0;
            for (const auto &Row : Entries) {
                const auto Key = Row.path_.toCaseFolded();
                auto It = First.constFind(Key);
                if (It == First.cend()) First.insert(Key, Row.path_);
                else if (*It != Row.path_) {
                    if (!Pairs++) Example = DirectoryView::tr("%1과 %2").arg(*It, Row.path_);
                }
            }
            if (Pairs) {
                if (Pairs > 1) Example += DirectoryView::tr(" 외 %1쌍").arg(Pairs - 1);
                const auto Side = Left && Right ? DirectoryView::tr("양쪽은") : Left ? DirectoryView::tr("왼쪽은") : DirectoryView::tr("오른쪽은");
                Notes << DirectoryView::tr("%1 대소문자를 구분하는 서버라서 %2을 따로 비교합니다").arg(Side, Example);
            }
        }
        return Notes.join(" · ");
    }
    void DirectoryView::updateRemoteStats(quint64 Hashes, quint64 Received)
    {
        const auto &Level = request_.directory_.level_;
        auto Basis = Level == "text" ? tr("텍스트 내용") : Level == "bytes" ? tr("파일 내용") : tr("크기와 수정 시각");
        const auto Peer = request_.file1_.startsWith("hc:", Qt::CaseInsensitive) || request_.file2_.startsWith("hc:", Qt::CaseInsensitive);
        const auto Format = Peer ? tr("기준: %1 · 다른 PC에서 해시 계산 %2개 · 받은 양 %3")
            : tr("기준: %1 · 서버에서 해시 계산 %2개 · 받은 양 %3");
        remoteStats_->setText(Format
            .arg(Basis).arg(Hashes).arg(QLocale().formattedDataSize(Received, 1, QLocale::DataSizeSIFormat)));
    }
    void DirectoryView::BeginComparison(const Request& Input)
    {
        Result pending; pending.directoryComplete_ = false; pending.directoryLevel_ = Input.directory_.level_;
        SetComparison(Input, pending); streaming_ = true; updatePicks(); findChild<QComboBox*>("directoryComparisonLevel")->setEnabled(false); viewMode_->setCurrentIndex(0); viewMode_->setEnabled(false);
        validatedStream_ = false;
        priority_->show(); priority_->setEnabled(false);
        roots_->setText(tr("폴더를 찾는 대로 표시합니다. 비교 대기 항목은 존재 여부와 내용을 확인 중입니다."));
    }
    void DirectoryView::ApplyProgress(const DirectoryProgress& Progress)
    {
        if (!streaming_) return;
        if (Progress.phase_ == "validate") validatedStream_ = true;
        if (!remoteStats_->isHidden()) updateRemoteStats(Progress.serverHashes_, Progress.receivedBytes_);
        if (!Progress.rows_.isEmpty()) treeModel_->ApplyProgress(Progress);
        if (!Progress.currentPath_.isEmpty()) {
            roots_->setText(tr("파일 비교 중 · %1% (%2 / %3) · %4")
                .arg(Progress.fileBytes_ ? int(100.0L * Progress.comparedBytes_ / Progress.fileBytes_) : 100)
                .arg(QLocale().formattedDataSize(Progress.comparedBytes_), QLocale().formattedDataSize(Progress.fileBytes_), Progress.currentPath_));
        } else if (Progress.phase_ == "validate") roots_->setText(tr("비교를 마친 항목의 변경 여부를 확인하고 있습니다."));
        else if (Progress.phase_ == "compare") roots_->setText(tr("파일 내용을 비교하고 있습니다."));
        const auto phase = Progress.phase_ == "scan" ? tr("폴더 열거 중") : Progress.phase_ == "compare" ? tr("파일 내용 비교 중") : tr("변경 여부 재확인 중");
        summary_->setText(Progress.total_ ? tr("%1 — %2 / %3 · 표시 %4개").arg(phase).arg(Progress.processed_).arg(Progress.total_).arg(treeModel_->VisibleEntries()) :
            tr("%1 — 발견 %2개 · 표시 %3개").arg(phase).arg(Progress.processed_).arg(treeModel_->VisibleEntries()));
        summary_->setText(summary_->text() + tr(" · 차이 %1 · 오류 %2 · 미확인 %3")
            .arg(treeModel_->Differences()).arg(treeModel_->Errors()).arg(treeModel_->Pending()));
        if (!remoteStats_->isHidden() && Progress.phase_ == "compare" && treeModel_->Entries().size() <= 1024) {
            auto Notice = remoteNotice(request_, treeModel_->Entries());
            if (!Notice.isEmpty()) summary_->setText(Notice);
        }
        if (picking_) updatePicks(); else openButton_->setEnabled(openable(currentEntry()));
    }
    void DirectoryView::EndProgress(bool PreserveRows)
    {
        if (streaming_ && PreserveRows)
        {
            roots_->setText(tr("비교가 중단되었습니다. 비교 대기 항목은 확인되지 않았습니다."));
            treeModel_->FinishProgress();
            listDeferred_ = treeMode_ && treeModel_->Entries().size() > 10000;
            if (!listDeferred_) model_->SetEntries(treeModel_->Entries());
        }
        priority_->hide();
        if (streaming_ && PreserveRows)
            summary_->setText(tr("중단됨 · 검증 미완료 · 차이 %1 · 오류 %2 · 미확인 %3")
                .arg(treeModel_->Differences()).arg(treeModel_->Errors()).arg(treeModel_->Pending()));
        streaming_ = false; viewMode_->setEnabled(true); findChild<QComboBox*>("directoryComparisonLevel")->setEnabled(true);
        findChild<QLineEdit*>("directoryQuery")->setEnabled(true); findChild<QComboBox*>("directoryStatusFilter")->setEnabled(true);
    }
    void DirectoryView::SetComparison(const Request& Input, const Result& Value)
    {
        const bool wasStreaming = streaming_;
        const auto selectedPath = wasStreaming ? currentEntry()["path"].toString() : QString{};
        const bool reuse = wasStreaming && Value.completion_ == "Complete" && treeModel_->Entries().size() == Value.entries_.size()
            && Input.directoryProgress_ == request_.directoryProgress_ && (!Input.directoryProgress_ ||
                (validatedStream_ && !treeModel_->Pending() && !Input.directoryProgress_->HasRows()));
        if (!reuse) clearPicks();
        const auto expanded = expandedPaths_; if (!reuse) expandedPaths_.clear();
        if (Input.file1_ != request_.file1_ || Input.file2_ != request_.file2_ || Input.file3_ != request_.file3_) mutationNotice_.clear();
        EndProgress(false); request_ = Input; comparison_ = Value;
        const QStringList Roots{Input.file1_, Input.file2_, Input.file3_, Input.base_};
        treeModel_->setProperty("remoteDirectory", std::any_of(Roots.cbegin(), Roots.cend(), RemotePath));
        treeModel_->SetCaseSensitive(std::any_of(Roots.cbegin(), Roots.cend(), [](const auto &Root) { return Root.startsWith("sftp:", Qt::CaseInsensitive); }));
        remoteStats_->setVisible(std::any_of(Roots.cbegin(), Roots.cend(), RemotePath));
        remoteNotice_.clear();
        const auto Caption = [&](QLabel *Label, bool Secondary) {
            auto Font = font();
            auto Palette = palette();
            if (!remoteStats_->isHidden()) {
                Font.setPixelSize(12);
                if (Secondary) Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(this)[fm::style::Token::Fg2]);
            }
            Label->setFont(Font);
            Label->setPalette(Palette);
        };
        Caption(remoteStats_, true);
        Caption(summary_, true);
        summary_->setContentsMargins(remoteStats_->isHidden() ? QMargins{} : QMargins{8, 4, 8, 4});
        for (int Side = 0; Side < 3; ++Side) {
            Caption(treeRoots_[Side], false);
            Caption(remoteStates_[Side], true);
            treeRoots_[Side]->setContentsMargins(remoteStats_->isHidden() ? QMargins{} : QMargins{16, 8, 0, 8});
            remoteStates_[Side]->setContentsMargins(0, 0, 24, 0);
            if (trees_[Side]->alternatingRowColors() == remoteStats_->isHidden()) continue;
            trees_[Side]->setAlternatingRowColors(remoteStats_->isHidden());
            trees_[Side]->setColumnWidth(Side * 3 + 1, remoteStats_->isHidden() ? 140 : 176);
            trees_[Side]->setColumnWidth(Side * 3 + 2, remoteStats_->isHidden() ? 100 : 112);
        }
        if (!remoteStats_->isHidden()) {
            updateRemoteStats(Value.serverHashes_, Value.receivedBytes_);
            remoteNotice_ = remoteNotice(Input, Value.entries_);
        }
        auto* level = findChild<QComboBox*>("directoryComparisonLevel");
        { const QSignalBlocker blocker(level); level->setCurrentIndex(level->findData(Input.directory_.level_)); }
        const bool independent = !Input.file3_.isEmpty(); pair_->setVisible(independent);
        model_->setProperty("independentThird", independent);
        { const QSignalBlocker blocker(pair_); pair_->setCurrentIndex(Input.directoryPair_ == std::array{0, 2} ? 1 : Input.directoryPair_ == std::array{1, 2} ? 2 : 0); }
        renameActions_[2]->setVisible(independent);
        deleteActions_[2]->setVisible(independent);
        auto* Plan = findChild<QPushButton*>("directoryMergePlan");
        Plan->setEnabled(Value.directoryComplete_ && Input.directory_.level_ != "metadata" && !Input.readOnlyInputs_);
        Plan->setToolTip(Input.directory_.level_ == "metadata" ? tr("병합 계획은 바이트 또는 텍스트 내용 비교 후 사용할 수 있습니다.") : QString{});
        table_->setColumnHidden(4, Input.base_.isEmpty() && !independent);
        treeModel_->SetMetadata(Input.directory_.level_ == "metadata");
        model_->setProperty("metadata", Input.directory_.level_ == "metadata");
        findChild<QPushButton*>("directoryVerify")->setVisible(Input.directory_.level_ == "metadata" && Value.completion_ == "Complete");
        if (reuse) treeModel_->FinishProgress(validatedStream_ ? &Value.entries_ : nullptr); else treeModel_->SetEntries(Value.entries_);
        // A hidden flat proxy sorts every row when populated. Build it only when
        // requested for large trees, using the same entry order for selection mapping.
        listDeferred_ = treeMode_ && Value.entries_.size() > 10000;
        model_->SetEntries(listDeferred_ ? DirectoryEntries{} : treeModel_->Entries());
        if (!reuse) treeFilter_->SetQuery(findChild<QLineEdit*>("directoryQuery")->text(), findChild<QComboBox*>("directoryStatusFilter")->currentIndex());
        for (int side = 0; side < 3; ++side)
        {
            trees_[side]->parentWidget()->setVisible(side < 2 || independent);
            if (!wasStreaming && side < activeSides()) trees_[side]->expandToDepth(0);
        }
        if (wasStreaming && !reuse)
        {
            for (const auto& path : expanded)
            {
                const auto index = treeFilter_->mapFromSource(treeModel_->ForPath(path));
                if (index.isValid()) for (int side = 0; side < activeSides(); ++side) trees_[side]->expand(index);
            }
            if (!selectedPath.isEmpty()) selectTree(treeFilter_->mapFromSource(treeModel_->ForPath(selectedPath)));
        }
        if (!picking_) updatePicks();
        updateRoots(); updateSelection();
        if (Value.completion_ == "Complete" && !pendingPosition_.isEmpty())
            RestorePosition(std::exchange(pendingPosition_, QJsonObject{}));
    }
    QJsonObject DirectoryView::Position() const
    {
        return {{"suffix", property("suffixPair").toString()}, {"path", currentEntry()["path"]}, {"mode", viewMode_->currentIndex()},
            {"scroll", (treeMode_ ? trees_[0]->verticalScrollBar() : table_->verticalScrollBar())->value()},
            {"query", findChild<QLineEdit*>("directoryQuery")->text()},
            {"status", findChild<QComboBox*>("directoryStatusFilter")->currentIndex()},
            {"sort", table_->horizontalHeader()->sortIndicatorSection()},
            {"descending", table_->horizontalHeader()->sortIndicatorOrder() == Qt::DescendingOrder}};
    }
    void DirectoryView::RestorePosition(QJsonObject Position)
    {
        setProperty("suffixPair", Position["suffix"].toString());
        viewMode_->setCurrentIndex(qBound(0, Position["mode"].toInt(), viewMode_->count() - 1));
        findChild<QLineEdit*>("directoryQuery")->setText(Position["query"].toString());
        findChild<QComboBox*>("directoryStatusFilter")->setCurrentIndex(qBound(0, Position["status"].toInt(), 4));
        const auto Path = Position["path"].toString();
        if (treeMode_) {
            const auto Index = treeFilter_->mapFromSource(treeModel_->ForPath(Path));
            if (Index.isValid()) { selectTree(Index); trees_[0]->scrollTo(Index); }
            trees_[0]->verticalScrollBar()->setValue(Position["scroll"].toInt());
        } else {
            table_->sortByColumn(qBound(0, Position["sort"].toInt(), 4), Position["descending"].toBool() ? Qt::DescendingOrder : Qt::AscendingOrder);
            for (int Row = 0; Row < model_->rowCount(); ++Row)
                if (model_->Entry(Row)["path"] == Path) { table_->setCurrentIndex(filter_->mapFromSource(model_->index(Row, 0))); break; }
            table_->verticalScrollBar()->setValue(Position["scroll"].toInt());
        }
    }
    void DirectoryView::updateRoots()
    {
        QStringList lines;
        if (!treeMode_) lines << tr("LEFT  %1").arg(CompareDisplay(request_.file1_)) << tr("RIGHT  %1").arg(CompareDisplay(request_.file2_));
        if (!request_.base_.isEmpty()) lines << tr("BASE  %1").arg(CompareDisplay(request_.base_));
        if (!treeMode_ && !request_.file3_.isEmpty()) lines << tr("FILE 3  %1").arg(CompareDisplay(request_.file3_));
        if (!request_.file3_.isEmpty()) lines << tr("독립 3폴더 비교 · 세 번째 폴더를 BASE로 해석하지 않음 · 선택한 비교 쌍으로 병합");
        lines << tr("링크·정션은 링크 자체만 비교하며 대상을 탐색하지 않습니다. 병합 전에 링크를 제외 필터로 제거하십시오.");
        lines << ((comparison_.directoryLevel_ == "metadata" ? tr("메타데이터 비교 — 크기·수정 시각만 검사, 내용 동일을 보장하지 않음") : comparison_.directoryLevel_ == "text" ? tr("텍스트 내용 비교 · 인코딩/BOM 차이 구분 · 바이너리/16 MiB 초과는 바이트 비교") : tr("바이트 비교")) +
            (comparison_.directoryFiltered_ ? tr(" · 포함/제외 필터 적용") : QString{}));
        if (!comparison_.directoryComplete_) lines << tr("일부 항목을 비교하지 못했습니다. ‘비교 불가만’ 필터에서 경로와 오류를 확인하십시오. 병합 계획은 제한됩니다.");
        QStringList issues;
        for (const auto& warning : comparison_.warnings_)
        {
            const auto item = warning.toObject();
            if (issues.size() < 32 && item.contains("root")) issues << CompareDisplay(item["root"].toString()) + "/" + item["path"].toString() + " — " + item["error"].toString();
        }
        roots_->setToolTip(issues.join('\n'));
        roots_->setText(lines.join('\n'));
    }
    void DirectoryView::SetListFont(const QFont& Font)
    {
        if (table_->font() == Font && trees_[0]->font() == Font) return;
        table_->setFont(Font); table_->verticalHeader()->setDefaultSectionSize(std::max(28, QFontMetrics(Font).height() + 10));
        for (auto* tree : trees_) { tree->setFont(Font); tree->doItemsLayout(); }
    }
    QJsonObject DirectoryView::currentEntry() const
    {
        return treeMode_ ? treeModel_->Entry(treeFilter_->mapToSource(trees_[0]->currentIndex())) :
            model_->Entry(filter_->mapToSource(table_->currentIndex()).row());
    }
    void DirectoryView::selectTree(const QModelIndex& Index)
    {
        if (!Index.isValid()) return;
        for (auto parent = Index.parent(); parent.isValid(); parent = parent.parent())
            for (int side = 0; side < activeSides(); ++side) trees_[side]->setExpanded(parent, true);
        trees_[0]->setCurrentIndex(Index);
        for (int side = 0; side < activeSides(); ++side) trees_[side]->scrollTo(Index.siblingAtColumn(side * 3), QAbstractItemView::EnsureVisible);
    }
    void DirectoryView::switchView(bool Tree)
    {
        if (Tree == treeMode_) return;
        clearPicks();
        const int row = treeMode_ ? trees_[0]->currentIndex().data(DirectoryTreeModel::EntryRole).toInt() : filter_->mapToSource(table_->currentIndex()).row();
        const bool selected = treeMode_ ? trees_[0]->currentIndex().isValid() : table_->currentIndex().isValid();
        if (!Tree && listDeferred_) { model_->SetEntries(treeModel_->Entries()); listDeferred_ = false; }
        treeMode_ = Tree; treeBox_->setVisible(Tree); table_->setVisible(!Tree); updateRoots();
        if (selected)
        {
            if (Tree) selectTree(treeFilter_->mapFromSource(treeModel_->ForEntry(row)));
            else { const auto index = filter_->mapFromSource(model_->index(row, 0)); table_->setCurrentIndex(index); table_->scrollTo(index); }
        }
        updateSelection();
    }
    QString DirectoryView::pickedPath(int Side, const QModelIndex& Source) const
    {
        if (!Source.isValid()) return {};
        const auto Item = treeModel_->Entry(Source);
        const auto Entry = Item[sideKeys[Side]].toObject();
        if (Item["status"] == "Error" || !file(Entry)) return {};
        return Entry["path"].toString(Item["path"].toString());
    }
    void DirectoryView::pickFile(int Side, const QModelIndex& Index)
    {
        const auto [First, Second] = request_.directoryPair_;
        if (Side != First && Side != Second) {
            summary_->setText(tr("비교할 두 패널을 위의 FILE 조합에서 먼저 선택하세요."));
            return;
        }
        if (!picking_) {
            // Only inherit a real selection, never the incidental current row
            // that Qt assigns when a tree receives focus.
            const int Other = Side == First ? Second : First;
            auto* Tree = trees_[Other];
            if (Tree->selectionModel()->isSelected(Tree->currentIndex()))
                picks_[Other] = treeFilter_->mapToSource(Tree->currentIndex().siblingAtColumn(0));
            picking_ = true;
            clearPicksKey_->setEnabled(true);
            for (int I = 0; I < activeSides(); ++I) {
                trees_[I]->setSelectionMode(QAbstractItemView::SingleSelection);
                if (I != First && I != Second) trees_[I]->selectionModel()->clear();
            }
        }
        picks_[Side] = treeFilter_->mapToSource(Index.siblingAtColumn(0));
        restorePicks();
        trees_[Side]->setFocus();
        updateSelection();
    }
    void DirectoryView::clearPicks()
    {
        if (!picking_) return;
        picking_ = false;
        clearPicksKey_->setEnabled(false);
        QScopedValueRollback Guard(syncing_, true);
        for (int Side = 0; Side < activeSides(); ++Side) {
            trees_[Side]->setSelectionMode(QAbstractItemView::ExtendedSelection);
            picks_[Side] = QModelIndex{};
            trees_[Side]->selectionModel()->clear();
        }
        updatePicks();
        updateSelection();
    }
    void DirectoryView::restorePicks()
    {
        QScopedValueRollback Guard(syncing_, true);
        for (int Side : request_.directoryPair_) {
            const auto Index = treeFilter_->mapFromSource(picks_[Side]);
            auto* Selection = trees_[Side]->selectionModel();
            Selection->setCurrentIndex(Index.siblingAtColumn(Side * 3), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
    }
    void DirectoryView::updatePicks()
    {
        bool Ready = true;
        for (int Side = 0; Side < activeSides(); ++Side) {
            auto* Label = treeRoots_[Side];
            const bool Active = Side == request_.directoryPair_[0] || Side == request_.directoryPair_[1];
            const auto Root = rootPath(request_, Side);
            const auto Path = pickedPath(Side, picks_[Side]);
            if (Active && Path.isEmpty()) Ready = false;
            const auto Title = activeSides() == 3 ? QString("FILE %1  ").arg(Side + 1) : Side ? tr("RIGHT  ") : tr("LEFT  ");
            QString Text = CompareDisplay(Root);
            auto *Dot = remoteDots_[Side];
            Dot->setVisible(RemotePath(Root));
            remoteStates_[Side]->setVisible(RemotePath(Root));
            if (RemotePath(Root)) {
                const auto Name = CompareConnectionName(Root);
                if (Text.startsWith(Name + ':') || Text.startsWith(Name + ' ')) Text.replace(Name.size(), 1, " › ");
                remoteStates_[Side]->setText(comparison_.directoryComplete_ || streaming_ ? tr("연결됨") : tr("확인 필요"));
                const auto Scale = Dot->devicePixelRatioF();
                QPixmap Icon(qRound(10 * Scale), qRound(10 * Scale));
                Icon.setDevicePixelRatio(Scale);
                Icon.fill(Qt::transparent);
                QPainter Paint(&Icon);
                Paint.setRenderHint(QPainter::Antialiasing);
                Paint.setPen(Qt::NoPen);
                Paint.setBrush(fm::style::themeColorsFor(Dot)[comparison_.directoryComplete_ || streaming_ ? fm::style::Token::Ok : fm::style::Token::Warn]);
                Paint.drawEllipse(QRectF(1, 1, 8, 8));
                Paint.end();
                Dot->setPixmap(Icon);
            }
            if (picking_) {
                if (!Active) Text = tr("비교 대상에서 제외");
                else if (Path.isEmpty()) Text = tr("Ctrl+클릭으로 파일 선택");
                else {
                    const QFontMetrics Metrics(Label->font());
                    Text = Metrics.elidedText(CompareDisplay(CompareChild(Root, Path)), Qt::ElideLeft,
                        std::max(80, Label->width() - Metrics.horizontalAdvance(Title)));
                }
            }
            Label->setText(Title + Text);
            Label->setToolTip(CompareDisplay(Path.isEmpty() ? Root : CompareChild(Root, Path)));
        }
        openButton_->setText(picking_ ? tr("선택 파일 비교") : tr("파일 비교 열기"));
        if (!picking_) return;
        openButton_->setEnabled(Ready);
        if (!streaming_) summary_->setText(Ready ? tr("Enter로 선택한 두 파일 비교 · 일반 클릭으로 같은 행 선택 · Esc로 해제")
            : tr("비교할 파일을 각 패널에서 Ctrl+클릭하세요. 폴더, 링크, 없는 파일은 선택할 수 없습니다."));
    }
    void DirectoryView::updateSelection()
    {
        const auto item = currentEntry();
        const int Mutable = canMutate() ? selectedSides() : 0;
        const bool independent = !request_.file3_.isEmpty(); pair_->setEnabled(!streaming_);
        for (int side = 0; side < 2; ++side) {
            auto* button = findChild<QPushButton*>(side == 0 ? "directoryCopyRight" : "directoryCopyLeft");
            const auto source = independent ? request_.directoryPair_[side] : side, target = independent ? request_.directoryPair_[1 - side] : 1 - side;
            button->setEnabled(request_.base_.isEmpty() && (Mutable & (1 << source)));
            button->setText(independent ? QString("FILE %1 → FILE %2").arg(source + 1).arg(target + 1) : side == 0 ? tr("선택 →") : tr("← 선택"));
            button->setToolTip(tr("선택한 항목을 복사하는 계획 검토: %1 → %2").arg(CompareDisplay(rootPath(request_, source)), CompareDisplay(rootPath(request_, target))));
        }
        for (int side = 0; side < 3; ++side)
        {
            const bool Enabled = side < activeSides() && (Mutable & (1 << side));
            renameActions_[side]->setEnabled(Enabled);
            deleteActions_[side]->setEnabled(Enabled);
        }
        findChild<QPushButton*>("directoryMergePlan")->setEnabled(canMutate() && request_.directory_.level_ != "metadata");
        if (picking_) {
            priority_->setEnabled(false);
            updatePicks();
            return;
        }
        if (streaming_) {
            priority_->setEnabled(!item.isEmpty() && request_.directoryProgress_ != nullptr);
            priority_->setText(tr("먼저 비교"));
            openButton_->setEnabled(openable(item)); return;
        }
        openButton_->setEnabled(openable(item));
        auto Counts = (treeMode_ ? tr("표시 %1 / 전체 %2개 · 반대편 파일을 Ctrl+클릭하면 서로 다른 행의 파일을 비교할 수 있습니다.")
            : tr("표시 %1 / 전체 %2개 · 다음·이전 차이 명령으로 이동")).arg(treeMode_ ? treeModel_->VisibleEntries() : filter_->rowCount()).arg(treeModel_->Entries().size());
        qsizetype Excluded = 0;
        if (comparison_.directories_) for (const auto& Root : *comparison_.directories_) Excluded += Root.excluded_;
        Counts.prepend(tr("범위 제외 %1 (패널 합계) · 결과 숨김 %2 · ").arg(Excluded)
            .arg(treeModel_->Entries().size() - (treeMode_ ? treeModel_->VisibleEntries() : filter_->rowCount())));
        summary_->setToolTip(mutationNotice_.isEmpty() ? Counts : mutationNotice_ + " · " + Counts);
        if (!remoteStats_->isHidden()) Counts = remoteNotice_.isEmpty()
            ? tr("표시 %1 / 전체 %2개").arg(treeMode_ ? treeModel_->VisibleEntries() : filter_->rowCount()).arg(treeModel_->Entries().size())
            : remoteNotice_;
        summary_->setText(mutationNotice_.isEmpty() ? Counts : mutationNotice_ + " · " + Counts);
    }
    void DirectoryView::OpenCurrent()
    {
        if (!open_ || Busy()) return;
        if (picking_) {
            const auto [First, Second] = request_.directoryPair_;
            const auto Left = pickedPath(First, picks_[First]);
            const auto Right = pickedPath(Second, picks_[Second]);
            if (Left.isEmpty() || Right.isEmpty()) return;
            if (streaming_ && request_.directoryProgress_) {
                request_.directoryProgress_->Prioritize(Right);
                request_.directoryProgress_->Prioritize(Left);
            }
            // An explicit pair has no implicit BASE, absent input or directory
            // navigation callback, even when its parent has three inputs.
            Request Pair;
            Pair.mode_ = "compare"; Pair.theme_ = request_.theme_;
            Pair.file1_ = CompareChild(rootPath(request_, First), Left);
            Pair.file2_ = CompareChild(rootPath(request_, Second), Right);
            Pair.encoding_ = request_.encoding_;
            Pair.inputEncodings_ = {request_.inputEncodings_[First], request_.inputEncodings_[Second], QString{}};
            Pair.readOnlyInputs_ = request_.readOnlyInputs_; Pair.resourceLifetime_ = request_.resourceLifetime_;
            Pair.memoryMiB_ = request_.memoryMiB_; Pair.textEquality_ = request_.textEquality_;
            open_(std::move(Pair));
            return;
        }
        const auto item = currentEntry();
        if (!openable(item)) return;
        if (streaming_ && request_.directoryProgress_) request_.directoryProgress_->Prioritize(item["path"].toString());
        Request next; next.mode_ = "compare"; next.encoding_ = request_.encoding_; next.theme_ = request_.theme_;
        next.readOnlyInputs_ = request_.readOnlyInputs_; next.resourceLifetime_ = request_.resourceLifetime_;
        next.nextDifferenceFile_ = [View = QPointer<DirectoryView>(this)](int Direction) { if (View && !View->Busy() && View->NavigateDifference(Direction, true)) View->OpenCurrent(); };
        if (!request_.file3_.isEmpty()) {
            const auto path = [&](int Side) { return CompareChild(rootPath(request_, Side), item[sideKeys[Side]].toObject()["path"].toString(item["path"].toString())); };
            if (file(item["left"].toObject()) && file(item["right"].toObject()) && file(item["base"].toObject())) { next.file1_ = path(0); next.file2_ = path(1); next.file3_ = path(2); next.inputEncodings_ = request_.inputEncodings_; }
            else { auto pair = request_.directoryPair_; if (!file(item[sideKeys[pair[0]]].toObject()) && !file(item[sideKeys[pair[1]]].toObject())) pair = {0, 2};
                next.file1_ = path(pair[0]); next.file2_ = path(pair[1]); next.allowMissingInputs_ = {!file(item[sideKeys[pair[0]]].toObject()), !file(item[sideKeys[pair[1]]].toObject())}; next.inputEncodings_ = {request_.inputEncodings_[pair[0]], request_.inputEncodings_[pair[1]], QString{}}; }
            open_(std::move(next)); return;
        }
        next.allowMissingInputs_ = {!file(item["left"].toObject()), !file(item["right"].toObject())};
        next.file1_ = CompareChild(request_.file1_, item["left"].toObject()["path"].toString(item["path"].toString()));
        next.file2_ = CompareChild(request_.file2_, item["right"].toObject()["path"].toString(item["path"].toString()));
        next.inputEncodings_ = request_.inputEncodings_;
        if (!request_.base_.isEmpty() && (file(item["base"].toObject()) || item["status"] == "Pending"))
            next.base_ = CompareChild(request_.base_, item["base"].toObject()["path"].toString(item["path"].toString()));
        open_(std::move(next));
    }
    bool DirectoryView::NavigateDifference(int Direction, bool FilesOnly)
    {
        if (!Direction) return false;
        if (picking_) clearPicks();
        if (treeMode_)
        {
            auto Cursor = treeFilter_->mapToSource(trees_[0]->currentIndex());
            QModelIndex First;
            for (;;) {
                Cursor = treeModel_->NextDifference(Cursor, Direction);
                if (!Cursor.isValid() || Cursor == First) return false;
                if (!First.isValid()) First = Cursor;
                if (FilesOnly && !openable(treeModel_->Entry(Cursor))) continue;
                selectTree(treeFilter_->mapFromSource(Cursor));
                return true;
            }
        }
        const int Count = filter_->rowCount();
        const auto Current = table_->currentIndex().row();
        for (int Offset = 1; Offset <= Count; ++Offset)
        {
            const int Row = Current < 0 ? (Direction > 0 ? Offset - 1 : Count - Offset) :
                (Current + (Direction > 0 ? Offset : -Offset) + Count) % Count;
            const auto Index = filter_->index(Row, 0);
            const auto Entry = model_->Entry(filter_->mapToSource(Index).row());
            if (DirectoryConfirmedDifference(Entry["status"].toString()) && (!FilesOnly || openable(Entry))) {
                table_->setCurrentIndex(Index); table_->scrollTo(Index); return true;
            }
        }
        return false;
    }
}
