#include "stdafx.h"
#include "compareWindow.hpp"
#include "runtime/compareStorage.hpp"
#include "UniqueLibs/remote/ui/questions.hpp"
#include "hexCompareView.hpp"
#include "UniqueLibs/ProductDefaults_Compare.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/errorPanelView.hpp"
#include "comparePalette.hpp"
#include "compareCommands.hpp"
#include "compareSettingsDialog.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/qtDialogFrame.hpp"
#include <fmwidgets/WindowChrome.h>
#include <fmwidgets/Menu.h>
#include <fmstyle/MenuIcons.h>
#include "largeTextView.hpp"
#include "largeTextMultiView.hpp"
#include "boundedEditor.hpp"
#include "saveRecoveryDialog.hpp"
#include "runtime/saveRecovery.hpp"
#include "runtime/gitTool.hpp"
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPlainTextEdit>
#include <QClipboard>
#include <QPushButton>
#include "mergeController.hpp"
#include "chunkGutter.hpp"
#include "scrollSynchronizer.hpp"
#include "multiPaneAlignment.hpp"
#include "findBar.hpp"
#include "overviewBar.hpp"
#include "directoryView.hpp"
#include "directoryMergeDialog.hpp"
#include "semanticView.hpp"
#include "extensionView.hpp"
#include <QApplication>
#include <QActionGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QFileDialog>
#include <QFontDialog>
#include <QFormLayout>
#include <QCheckBox>
#include <QStyle>
#include <QFontInfo>
#include <QToolButton>
#include <QLabel>
#include <QJsonDocument>
#include <QDateTime>
#include "../../commonLibs/Qt/sha256.hpp"
#include <QMenuBar>
#include <QMessageBox>
#include <QInputDialog>
#include <QPointer>
#include <QLineEdit>
#include <functional>
#include <future>
#include "archiveCompareView.hpp"
#include <QScrollBar>
#include "compareSettings.hpp"
#include <QSignalBlocker>
#include <QSplitter>
#include <QStatusBar>
#include <fmwidgets/ProgressBar.h>
#include <QToolBar>
#include <QTimer>
#include <QTreeWidget>
#include <QTableView>
#include <QHeaderView>
#include <QDebug>
#include <QTabWidget>
#include <QTextBlock>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QtConcurrentRun>
#include <fmstyle/ThemeManager.h>
#include <ScintillaEditBase.h>
#include <Scintilla.h>
#include <ILexer.h>
#include <Lexilla.h>
#include "compareSyntax.hpp"
#include "runtime/sourceWorkerHost.hpp"

namespace hc::compare
{
    namespace
    {
        QByteArray contents(ScintillaEditBase* Editor)
        {
            const auto length = Editor->send(SCI_GETLENGTH);
            QByteArray result(qsizetype(length) + 1, '\0');
            Editor->send(SCI_GETTEXT, uptr_t(result.size()), reinterpret_cast<sptr_t>(result.data()));
            result.resize(qsizetype(length)); return result;
        }
        sptr_t color(const QColor& Color) { return Color.red() | (Color.green() << 8) | (Color.blue() << 16); }
        // "product" follows HyperCommander's general.themeMode (set by main from its settings); light · dark override it.
        fm::style::ThemeManager::Scheme themeScheme(const QString& Mode)
        {
            using Scheme = fm::style::ThemeManager::Scheme;
            const auto effective = Mode == "product" ? qApp->property("hc.productThemeMode").toString() : Mode;
            return effective == "dark" ? Scheme::Dark : effective == "light" ? Scheme::Light : Scheme::System;
        }
    }
    class ChangeRows final : public QAbstractTableModel
    {
    public:
        explicit ChangeRows(QObject* Parent) : QAbstractTableModel(Parent) {}
        void SetPair(std::shared_ptr<const PairComparison> Pair)
        {
            beginResetModel();
            pair_ = std::move(Pair);
            endResetModel();
        }
        int rowCount(const QModelIndex& Parent = {}) const override
        { return !Parent.isValid() && pair_ ? int(pair_->changes_.size()) : 0; }
        int columnCount(const QModelIndex& = {}) const override { return 3; }
        QVariant data(const QModelIndex& Index, int Role) const override
        {
            if (!Index.isValid() || Role != Qt::DisplayRole || Index.row() >= rowCount()) return {};
            const auto& Change = pair_->changes_[Index.row()];
            return QString::number(1 + (Index.column() == 0 ? std::size_t(Index.row()) :
                Index.column() == 1 ? Change.begin_ : Change.otherBegin_));
        }
        QVariant headerData(int Section, Qt::Orientation Orientation, int Role) const override
        {
            if (!pair_ || Role != Qt::DisplayRole || Orientation != Qt::Horizontal || Section < 0 || Section > 2) return {};
            return Section ? QString("FILE %1").arg(pair_->inputs_[Section - 1] + 1) : tr("차이");
        }
    private:
        std::shared_ptr<const PairComparison> pair_;
    };
    class ComparisonPreviewView final : public QWidget
    {
    public:
        ComparisonPreviewView(const Request& Input, QWidget* Parent) : QWidget(Parent)
        {
            setObjectName("hc.compare.preview");
            auto* root = new QVBoxLayout(this);
            status_ = new QLabel;
            status_->setObjectName("comparePreviewStatus");
            root->addWidget(status_);
            auto* panes = new QSplitter(Qt::Horizontal);
            root->addWidget(panes, 1);
            const std::array paths{Input.file1_, Input.file2_, Input.base_.isEmpty() ? Input.file3_ : Input.base_};
            for (int side = 0; side < int(paths.size()) && !paths[side].isEmpty(); ++side) {
                auto* pane = new QWidget;
                auto* column = new QVBoxLayout(pane);
                column->setContentsMargins(0, 0, 0, 0);
                auto* label = new QLabel((RemotePath(paths[side]) ? CompareDisplay(paths[side]).section('/', -1) : QFileInfo(paths[side]).fileName()));
                label->setTextFormat(Qt::PlainText);
                label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                label->setToolTip(paths[side]);
                column->addWidget(label);
                text_[side] = new QPlainTextEdit;
                text_[side]->setObjectName(QString("comparePreviewText%1").arg(side));
                text_[side]->setReadOnly(true);
                text_[side]->setLineWrapMode(QPlainTextEdit::NoWrap);
                column->addWidget(text_[side], 1);
                if (side < 2) {
                    images_[side] = new QLabel;
                    images_[side]->setAlignment(Qt::AlignCenter);
                    column->addWidget(images_[side], 1);
                    images_[side]->hide();
                }
                panes->addWidget(pane);
            }
            panes_ = panes;
            entries_ = new QTreeWidget;
            entries_->setHeaderLabels({tr("경로"), tr("상태")});
            entries_->setObjectName("comparePreviewEntries");
            entries_->setUniformRowHeights(true);
            root->addWidget(entries_, 1);
            entries_->hide();
        }
        bool Restore(const QVector<ScintillaEditBase*>& Editors) const
        {
            bool Moved = false;
            for (int Side = 0; Side < Editors.size() && Side < int(text_.size()); ++Side)
            {
                auto* Preview = text_[Side];
                if (!Preview || Preview->isHidden()) continue;
                const auto Cursor = Preview->textCursor();
                const int Top = Preview->verticalScrollBar()->value(), X = Preview->horizontalScrollBar()->value();
                if (!Top && !X && !Cursor.position() && !Cursor.anchor() && !Preview->hasFocus()) continue;
                Moved = true;
                auto* Editor = Editors[Side];
                // QTextCursor counts UTF-16 code units. Resolve each endpoint
                // relative to its logical line so CRLF and UTF-8 remain intact.
                const auto Byte = [&](int Position) {
                    const auto Block = Preview->document()->findBlock(Position);
                    if (!Block.isValid()) return sptr_t(0);
                    return Editor->send(SCI_POSITIONFROMLINE, Block.blockNumber()) +
                        Block.text().left(Position - Block.position()).toUtf8().size();
                };
                Editor->send(SCI_SETSEL, Byte(Cursor.anchor()), Byte(Cursor.position()));
                Editor->send(SCI_SETFIRSTVISIBLELINE, Editor->send(SCI_VISIBLEFROMDOCLINE, Top));
                Editor->send(SCI_SETXOFFSET, X);
                if (Preview->hasFocus()) Editor->setFocus(Qt::OtherFocusReason);
            }
            return Moved;
        }
        void Apply(const ComparisonPreview& Preview, const QFont& Font)
        {
            using Kind = ComparisonPreview::Kind;
            panes_->setVisible(Preview.kind_ != Kind::Archive);
            entries_->setVisible(Preview.kind_ == Kind::Archive);
            if (Preview.kind_ == Kind::Archive) {
                if (archiveGeneration_ != Preview.generation_) {
                    entries_->clear();
                    archiveGeneration_ = Preview.generation_;
                }
                while (entries_->topLevelItemCount() < Preview.entries_.size()) {
                    const auto item = Preview.entries_[entries_->topLevelItemCount()].toObject();
                    const auto state = item["state"].toString();
                    new QTreeWidgetItem(entries_, {item["path"].toString(),
                        state == "Equal" ? tr("동일") : state == "LeftOnly" ? tr("왼쪽만 존재") :
                        state == "RightOnly" ? tr("오른쪽만 존재") : tr("차이")});
                }
                status_->setText(tr("비교된 항목 %1개").arg(Preview.compared_[0]));
                return;
            }
            if (Preview.kind_ == Kind::Image) {
                for (int side = 0; side < 2; ++side) {
                    text_[side]->hide();
                    images_[side]->show();
                    const auto& image = Preview.images_[side];
                    if (raster_[side] == image) continue;
                    raster_[side] = image;
                    const auto width = image["width"].toInt(), height = image["height"].toInt();
                    const auto bytes = QByteArray::fromBase64(image["rgba"].toString().toLatin1());
                    if (width > 0 && width <= 256 && height > 0 && height <= 256 && bytes.size() == width * height * 4)
                        images_[side]->setPixmap(QPixmap::fromImage(QImage(reinterpret_cast<const uchar*>(bytes.constData()),
                            width, height, width * 4, QImage::Format_RGBA8888).copy()));
                }
                status_->setText(Preview.compared_[0] ? tr("%1행 비교됨 · 다른 픽셀 %2개").arg(Preview.compared_[0]).arg(Preview.different_)
                    : tr("이미지 준비 중…"));
                return;
            }
            for (int side = 0; side < int(text_.size()) && text_[side]; ++side) {
                auto* editor = text_[side];
                editor->setFont(Font);
                if (applied_[side] != Preview.text_[side]) {
                    applied_[side] = Preview.text_[side];
                    editor->setPlainText(QString::fromUtf8(applied_[side]));
                }
                if (side >= 2) continue;
                QList<QTextEdit::ExtraSelection> highlights;
                auto mark = CompareColor("barModified", CompareIsDark()); mark.setAlpha(70);
                for (const auto& change : Preview.changes_) {
                    const auto first = side ? change.otherBegin_ : change.begin_;
                    const auto last = side ? change.otherEnd_ : change.end_;
                    if (first >= std::size_t(editor->blockCount())) break;
                    for (auto block = editor->document()->findBlockByNumber(int(first)); block.isValid() && std::size_t(block.blockNumber()) < last && highlights.size() < 4096; block = block.next()) {
                        QTextEdit::ExtraSelection selection;
                        selection.cursor = QTextCursor(block);
                        selection.format.setBackground(mark);
                        selection.format.setProperty(QTextFormat::FullWidthSelection, true);
                        highlights.append(selection);
                    }
                }
                editor->setExtraSelections(highlights);
            }
            status_->setText(Preview.compared_[0] || Preview.compared_[1]
                ? tr("비교된 줄 %1 / %2 · 차이 %3구간").arg(Preview.compared_[0]).arg(Preview.compared_[1]).arg(Preview.different_)
                : tr("원본 읽는 중…"));
            status_->setText(tr("읽기 전용 미리보기 · 앞부분만 표시 · %1").arg(status_->text()));
        }
    private:
        QLabel* status_ = nullptr;
        QSplitter* panes_ = nullptr;
        QTreeWidget* entries_ = nullptr;
        std::array<QPlainTextEdit*, 3> text_{};
        std::array<QLabel*, 2> images_{};
        std::array<QByteArray, 3> applied_;
        std::array<QJsonObject, 2> raster_;
        std::uint64_t archiveGeneration_ = 0;
    };
    CompareWindow::CompareWindow(Request Input) : request_(std::move(Input))
    {
        setWindowTitle("HyperCompare"); resize(1280, 800);
        Preferences settings;
        if (request_.preferDirectorySetting_ && !request_.headless_ && request_.mode_ == "directory")
            request_.directory_.level_ = settings.Value("directory/level").toString();
        SetActiveCompareSettings(CompareSettings::Load());
        // The former bool is read once: a saved dark choice stays dark, anything else follows the product.
        themeMode_ = ActiveCompareSettings().theme_;
        if (!request_.theme_.isEmpty()) themeMode_ = request_.theme_;
        if (themeMode_ != "light" && themeMode_ != "dark") themeMode_ = "product";
        { auto& theme = fm::style::ThemeManager::instance(); theme.setScheme(themeScheme(themeMode_)); dark_ = theme.colors().isDark(); }
        const auto& Fonts = ActiveCompareSettings().fonts_;
        uiFont_ = Fonts[0]; listFont_ = Fonts[1]; textFont_ = Fonts[2];
        auto* layout = new QSplitter(Qt::Vertical, this);
        auto* sources = new QWidget(layout); sources_ = sources; auto* row = new QHBoxLayout(sources); row->setContentsMargins(0, 0, 0, 0); row->setSpacing(0);
        panes_ = new QSplitter(Qt::Horizontal, sources); overview_ = new OverviewBar(sources);
        row->addWidget(overview_); row->addWidget(panes_, 1);
        details_ = new QTabWidget(layout); details_->setObjectName("comparisonDetails");
        changes_ = new QTreeWidget(details_); semantic_ = new SemanticView(details_);
        details_->addTab(changes_, tr("줄 차이")); details_->addTab(semantic_, tr("함수 변경")); details_->setTabVisible(1, false);
        layout->addWidget(sources); layout->addWidget(details_);
        connect(details_, &QTabWidget::currentChanged, this, [layout](int Index) { if (Index == 1) layout->setSizes({500, 240}); });
        semantic_->pairChanged_ = [this](int Index) { if (!busy() && result_.operation_ == "compare3") pairSelector_->setCurrentIndex(Index); };
        semantic_->reveal_ = [this](int A, const QJsonObject& First, int B, const QJsonObject& Second) {
            if (busy()) return;
            if (scroll_) scroll_->SetEnabled(false);
            if (multi_) multi_->SetEnabled(false);
            for (const auto& entry : {std::pair{A, First}, std::pair{B, Second}})
            {
                if (entry.second.isEmpty() || entry.first < 0 || entry.first >= result_.inputs_.size() || entry.first >= editors_.size()) continue;
                auto* editor = editors_[entry.first]; editor->send(SCI_SETSEL, uptr_t(entry.second["begin"].toInt()), entry.second["end"].toInt());
                editor->send(SCI_SCROLLRANGE, uptr_t(entry.second["begin"].toInt()), entry.second["end"].toInt());
            }
            if (scroll_) scroll_->SetEnabled(syncScroll_->isChecked() && !multi_);
            if (multi_) multi_->SetEnabled(syncScroll_->isChecked());
        };
        directory_ = new DirectoryView(layout); layout->addWidget(directory_); directory_->hide();
        directory_->activityChanged_ = [this] { updateMerge(); cancel_->setEnabled(busy()); if (closing_ && !busy()) close(); };
        directory_->open_ = [this](Request Input) {
            if (busy() && !directoryStreaming_) return; Input.theme_ = themeMode_;
            auto* window = new CompareWindow(std::move(Input)); window->setAttribute(Qt::WA_DeleteOnClose);
            auto* Return = window->findChild<QMenuBar*>()->addAction(tr("폴더로 돌아가기"));
            Return->setShortcut(QKeySequence(hc::defaults::compare::AuxiliaryShortcut("directory.return"))); Return->setObjectName("returnDirectory");
            connect(Return, &QAction::triggered, this, [this] { if (isMinimized()) showNormal(); raise(); activateWindow(); directory_->setFocus(); });
            connect(this, &QObject::destroyed, Return, [Return] { Return->setEnabled(false); });
            window->show();
        };
        directory_->levelChanged_ = [this](const QString& Level) {
            if (busy() || closing_) return; request_.directory_.level_ = Level; Preferences{}.SetValue("directory/level", Level); start();
        };
        panes_->setChildrenCollapsible(false); layout->setChildrenCollapsible(false);
        changes_->setHeaderLabels({tr("차이 / 경로"), tr("왼쪽"), tr("오른쪽")});
        changes_->setObjectName("compareChanges");
        virtualChanges_ = new QTableView(details_);
        virtualChanges_->setObjectName("compareChangeRows");
        virtualChanges_->setModel(new ChangeRows(virtualChanges_));
        virtualChanges_->setSelectionBehavior(QAbstractItemView::SelectRows);
        virtualChanges_->setSelectionMode(QAbstractItemView::SingleSelection);
        virtualChanges_->verticalHeader()->hide();
        virtualChanges_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        details_->addTab(virtualChanges_, tr("줄 차이"));
        details_->setTabVisible(2, false);
        connect(virtualChanges_->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex& Index) { selectVirtualChange(Index.row()); });
        changes_->setRootIsDecorated(false); changes_->setUniformRowHeights(true);
        layout->setStretchFactor(0, 4); layout->setStretchFactor(1, 1); layout->setSizes({560, 140}); setCentralWidget(layout);
        auto* tools = addToolBar(tr("비교")); tools->setObjectName("comparisonToolbar");
        tools->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        openFiles_ = tools->addAction(tr("파일 열기"), this, &CompareWindow::openInputs);
        openFolders_ = tools->addAction(tr("디렉터리 열기"), this, &CompareWindow::openDirectories);
        auto* compareAgain = tools->addAction(tr("다시 비교"), this, [this] { if (!busy()) start(true); });
        compareAgain->setObjectName("compareAgain");
        reintegrate_ = tools->addAction(tr("원본 변경 재통합"), this, [this] { if (merge_ && !busy()) start(true, true); });
        reintegrate_->setObjectName("reintegrateResult"); reintegrate_->setEnabled(false);
        reintegrate_->setToolTip(tr("수동 RESULT와 새 원본의 변경을 재통합합니다. 겹치는 수정은 적용하지 않으며, 성공 후 전체 재검토가 필요합니다. 실행 취소할 수 있습니다."));
        cancel_ = tools->addAction(tr("취소"), this, [this] { CancelRemoteRequest(); state_->setText(tr("취소 요청 중")); });
        cancel_->setEnabled(false);
        save_ = tools->addAction(tr("결과 저장"), this, &CompareWindow::save); save_->setEnabled(false);
        pairSelector_ = new QComboBox(tools); pairSelector_->setObjectName("comparePairSelector");
        pairSelector_->setAccessibleName(tr("비교 쌍"));
        pairSelector_->addItems({tr("FILE 1 ↔ FILE 2"), tr("FILE 1 ↔ FILE 3"), tr("FILE 2 ↔ FILE 3")});
        pairSelector_->setToolTip(tr("선택한 두 원본에 차이 강조·정렬·개요·탐색을 적용합니다. 열린 입력 내용으로 전환하며 파일을 다시 읽으려면 ‘다시 비교’를 사용합니다."));
        pairSelectorAction_ = tools->addWidget(pairSelector_); pairSelectorAction_->setVisible(false);
        connect(pairSelector_, &QComboBox::currentIndexChanged, this, [this](int Index) {
            if (busy() || result_.operation_ != "compare3" || Index < 0 || Index > 2 || !result_.pairViews_[std::size_t(Index)]) return;
            pairIndex_ = Index; applyPairView(); rebuildGutters(); rebuildMultiAlignment(); applyAppearance(); updateMerge();
            state_->setText(tr("%1 — 차이 %2개 · 전체 3파일: %3").arg(pairSelector_->currentText()).arg(currentPair()->changes_.size()).arg(result_.outcome_));
        });
        wholeActions_.push_back(tools->addAction(tr("왼쪽 전체 선택"), this, [this] { chooseSide(0); }));
        wholeActions_.push_back(tools->addAction(tr("오른쪽 전체 선택"), this, [this] { chooseSide(1); }));
        wholeActions_.push_back(tools->addAction(tr("전체 수동 완료"), this, [this] {
            if (!merge_ || busy()) return;
            try { merge_->ChooseAll(Resolution::Manual); }
            catch (const Failure& error) { state_->setText(hc::ui::ErrorText(error.code_)); }
        }));
        for (auto* action : wholeActions_) action->setEnabled(false);
        addToolBarBreak(); auto* mergeTools = addToolBar(tr("블록 병합")); mergeTools->setObjectName("mergeToolbar");
        mergeTools->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        auto* previous = mergeTools->addAction(tr("이전 차이"), this, [this] { if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) large->NavigateDifference(-1); else navigateBlock(-1); });
        auto* next = mergeTools->addAction(tr("다음 차이"), this, [this] { if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) large->NavigateDifference(1); else navigateBlock(1); });
        auto* Unresolved = mergeTools->addAction(tr("다음 미해결"), this, [this] {
            if (!merge_ || busy()) return;
            const auto& Blocks = merge_->Model().State();
            const int At = changes_->indexOfTopLevelItem(changes_->currentItem());
            for (int Step = 1; Step <= int(Blocks.size()); ++Step) {
                const int Index = (At + Step) % int(Blocks.size());
                if (Blocks[Index].resolution_ != Resolution::Unresolved) continue;
                auto* Target = changes_->topLevelItem(Index);
                if (Target == changes_->currentItem()) selectBlock(); else changes_->setCurrentItem(Target);
                break;
            }
        });
        Unresolved->setObjectName("nextUnresolved"); Unresolved->setToolTip(tr("결정이 끝난 블록을 건너뛰고 다음 미해결 충돌로 이동합니다.")); Unresolved->setShortcut(QKeySequence(hc::defaults::compare::AuxiliaryShortcut("merge.nextUnresolved")));

        for (const auto& choice : {std::pair{tr("블록 LEFT"), Resolution::Left}, {tr("블록 RIGHT"), Resolution::Right},
            {tr("블록 BASE"), Resolution::Base}, {tr("LEFT → RIGHT"), Resolution::LeftThenRight},
            {tr("RIGHT → LEFT"), Resolution::RightThenLeft}, {tr("블록 제거"), Resolution::Omit}, {tr("블록 수동 완료"), Resolution::Manual}})
        {
            auto* action = mergeTools->addAction(choice.first, this, [this, value = choice.second] { chooseBlock(value); });
            blockActions_.push_back(action); action->setEnabled(false);
            if (choice.second == Resolution::Base) baseChoice_ = action;
        }
        // 메뉴는 fm::ui::Menu — 메뉴에서만 단색 그림(fm.menuIcon)을 쓰고 도구 모음은 아래 QStyle 아이콘 그대로(시안 12차)
        const auto addMenu = [this](const QString& Title) { auto* Menu = new fm::ui::Menu(Title, menuBar()); menuBar()->addMenu(Menu); return Menu; };
        auto* fileMenu = addMenu(tr("파일"));
        auto* HexOpen = fileMenu->addAction(tr("Hex 비교 열기…"), this, [this] {
            const auto Left = QFileDialog::getOpenFileName(this, tr("Hex 왼쪽 파일")); if (Left.isEmpty()) return;
            const auto Right = QFileDialog::getOpenFileName(this, tr("Hex 오른쪽 파일")); if (Right.isEmpty()) return;
            Request Input; Input.file1_ = Left; Input.file2_ = Right; Input.hex_ = true;
            auto* Window = new CompareWindow(Input); Window->setAttribute(Qt::WA_DeleteOnClose); Window->show();
        }); HexOpen->setObjectName("openHexCompare");
        auto* HexCurrent = fileMenu->addAction(tr("현재 파일을 Hex로 비교"), this, [this] {
            if (request_.file1_.isEmpty() || request_.file2_.isEmpty() || busy()) return;
            Request Input; Input.file1_ = request_.file1_; Input.file2_ = request_.file2_; Input.hex_ = true;
            Input.readOnlyInputs_ = request_.readOnlyInputs_; Input.resourceLifetime_ = request_.resourceLifetime_;
            auto* Window = new CompareWindow(Input); Window->setAttribute(Qt::WA_DeleteOnClose); Window->show();
        }); HexCurrent->setObjectName("compareCurrentHex");
        fileMenu->addActions({openFiles_, openFolders_, save_}); fileMenu->addSeparator();
        auto* threeFolders = fileMenu->addAction(tr("독립 3폴더 열기…"), this, [this] { openDirectories(true); }); threeFolders->setObjectName("openThreeDirectories");
        connect(openFolders_, &QAction::changed, threeFolders, [this, threeFolders] { threeFolders->setEnabled(openFolders_->isEnabled()); });
        exportReport_ = fileMenu->addAction(tr("비교 보고서 내보내기…"), this, [this] {
            if (!exportReport_->isEnabled()) return;
            if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) { Hex->ExportReport(); return; }
            QFileDialog dialog(this, tr("비교 보고서 내보내기"), {}, tr("JSON 보고서 (*.json)"));
            dialog.setAcceptMode(QFileDialog::AcceptSave); dialog.setDefaultSuffix("json");
            if (dialog.exec() == QDialog::Accepted) ExportReport(dialog.selectedFiles().front(), true);
        });
        exportReport_->setObjectName("exportComparisonReport"); exportReport_->setEnabled(false);
        recoveryAction_ = fileMenu->addAction(tr("저장 복구…"), this, [this] {
            if (busy()) return;
            if (recoveryDialog_) { recoveryDialog_->show(); recoveryDialog_->raise(); recoveryDialog_->activateWindow(); return; }
            auto* dialog = new SaveRecoveryDialog(request_, this); recoveryDialog_ = dialog; dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->activityChanged_ = [this] { QTimer::singleShot(0, this, [this] { updateMerge(); if (closing_ && !busy()) close(); }); };
            updateMerge(); dialog->show();
        });
        recoveryAction_->setObjectName("openSaveRecovery");
        auto* gitSetup = fileMenu->addAction(tr("Git 연동 설정…"), this, [this] {
            auto* dialog = new QDialog(this); dialog->setObjectName("gitSetupDialog"); dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle(tr("Git 연동 설정")); dialog->resize(800, 480);
            auto* layout = new QVBoxLayout(dialog);
            auto* explanation = new QLabel(tr("git config --local --edit로 저장소 설정을 열어 아래 내용을 기존 항목과 병합하십시오.\n"
                "일반 파일 충돌과 add/add를 지원합니다. 삭제·복잡한 이름 변경·파일 모드 충돌은 지원하지 않습니다."), dialog);
            explanation->setWordWrap(true); layout->addWidget(explanation);
            auto* text = new QPlainTextEdit(dialog); text->setObjectName("gitSetupConfig"); text->setReadOnly(true); text->setFont(textFont_);
            text->setLineWrapMode(QPlainTextEdit::NoWrap); text->setAccessibleName(tr("Git 연동 설정 내용"));
            try { text->setPlainText(GitToolConfig(QCoreApplication::applicationDirPath() + "/HyperCompareCli.exe")); }
            catch (const std::exception& error) { text->setPlainText(QString::fromUtf8(error.what())); }
            layout->addWidget(text);
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog); auto* copy = buttons->addButton(tr("설정 복사"), QDialogButtonBox::ActionRole);
            buttons->button(QDialogButtonBox::Close)->setText(tr("닫기"));
            copy->setObjectName("copyGitSetup"); connect(copy, &QPushButton::clicked, dialog, [text] { QApplication::clipboard()->setText(text->toPlainText()); });
            // 종이색: 이 창의 할 일은 설정 복사 — 시안(cp-x-git-setup .df)처럼 주 단추로 그려 바닥 줄 오른쪽 끝(닫기 · 설정 복사)에 둔다.
            // 기본 단추(Enter)는 바꾸지 않는다(모양만).
            if (fm::style::themeColorsFor(dialog).isPaperFluent()) fm::style::setButtonRole(copy, fm::style::ButtonRole::Primary);
            connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close); layout->addWidget(buttons);
            explanation->hide(); hc::ui::ApplyDialogFrame(dialog, buttons, {{}, explanation->text(), fm::ui::glyph::Info}); dialog->show();
        });
        gitSetup->setObjectName("openGitSetup");
        saveWork_ = fileMenu->addAction(tr("작업 저장..."), this, [this] {
            if ((!merge_ && !result_.largeText_) || busy()) return;
            QFileDialog dialog(this, tr("병합 작업 저장"), workPath_, tr("HyperCompare 작업 (*.hcmerge *.hclarge)"));
            dialog.setAcceptMode(QFileDialog::AcceptSave); dialog.setDefaultSuffix(result_.largeText_ ? "hclarge" : "hcmerge");
            if (dialog.exec() == QDialog::Accepted && !dialog.selectedFiles().isEmpty()) SaveWork(dialog.selectedFiles().front(), true);
        });
        loadWork_ = fileMenu->addAction(tr("작업 불러오기..."), this, [this] {
            if ((!merge_ && !result_.largeText_) || busy()) return;
            const auto path = QFileDialog::getOpenFileName(this, tr("병합 작업 불러오기"), workPath_, tr("HyperCompare 작업 (*.hcmerge *.hclarge)"));
            if (!path.isEmpty()) LoadWork(path);
        });
        recoverWork_ = fileMenu->addAction(tr("작업 결과 텍스트 복구…"), this, [this] {
            if (!recoverWork_->isEnabled()) return;
            const auto path = QFileDialog::getOpenFileName(this, tr("변경된 입력의 작업 결과 복구"), workPath_, tr("HyperCompare 작업 (*.hcmerge *.hclarge)"));
            if (!path.isEmpty()) RecoverWork(path);
        });
        recoverWork_->setObjectName("recoverMergeWork"); recoverWork_->setEnabled(false);
        recoverWork_->setToolTip(tr("같은 입력 경로의 저장된 RESULT만 복원합니다. 이전 해결 상태는 폐기하며 전체 재검토가 필요합니다. 실행 취소할 수 있습니다."));
        importDecisions_ = fileMenu->addAction(tr("결정 계획 불러오기…"), this, [this] {
            if (!importDecisions_->isEnabled()) return;
            const auto path = QFileDialog::getOpenFileName(this, tr("결정 계획 불러오기"), {}, tr("JSON 결정 계획 (*.json)"));
            if (!path.isEmpty()) ImportDecisions(path);
        });
        exportDecisions_ = fileMenu->addAction(tr("결정 계획 내보내기…"), this, [this] {
            if (!exportDecisions_->isEnabled()) return;
            QFileDialog dialog(this, tr("결정 계획 내보내기"), {}, tr("JSON 결정 계획 (*.json)"));
            dialog.setAcceptMode(QFileDialog::AcceptSave); dialog.setDefaultSuffix("json");
            if (dialog.exec() == QDialog::Accepted) ExportDecisions(dialog.selectedFiles().front(), true);
        });
        importDecisions_->setObjectName("importDecisionPlan"); exportDecisions_->setObjectName("exportDecisionPlan");
        importDecisions_->setEnabled(false); exportDecisions_->setEnabled(false);
        importDecisions_->setToolTip(tr("CLI 결정 계획을 RESULT에 적용합니다. 실행 취소할 수 있습니다."));
        exportDecisions_->setToolTip(tr("현재 블록 선택을 CLI -decisions용 JSON으로 저장합니다."));

        saveWork_->setEnabled(false); loadWork_->setEnabled(false);
        auto* editMenu = addMenu(tr("편집"));
        undo_ = editMenu->addAction(tr("실행 취소"), this, [this] { inputUndo(false); });
        redo_ = editMenu->addAction(tr("다시 실행"), this, [this] { inputUndo(true); });
        undo_->setEnabled(false); redo_->setEnabled(false);
        find_ = new FindBar(this); addToolBar(Qt::BottomToolBarArea, find_);
        editMenu->addSeparator();
        auto* find = editMenu->addAction(tr("찾기"), this, [this] { if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) Hex->FindCommand(0); else if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) large->FindCommand(0); else find_->Open(); });
        auto* findNext = editMenu->addAction(tr("다음 찾기"), this, [this] { if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) Hex->FindCommand(1); else if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) large->FindCommand(1); else find_->Find(false); });
        auto* findPrevious = editMenu->addAction(tr("이전 찾기"), this, [this] { if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) Hex->FindCommand(-1); else if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) large->FindCommand(-1); else find_->Find(true); });
        auto* findAll = editMenu->addAction(tr("모두 찾기"), find_, &FindBar::FindAll);
        findActions_ = {find, findNext, findPrevious, findAll}; for (auto* action : findActions_) action->setEnabled(false);
        auto* closeFind = new QAction(this); closeFind->setShortcut(QKeySequence(hc::defaults::compare::AuxiliaryShortcut("find.close"))); closeFind->setEnabled(false); addAction(closeFind);
        connect(closeFind, &QAction::triggered, find_, &FindBar::Close);
        connect(find_, &QToolBar::visibilityChanged, closeFind, &QAction::setEnabled);
        auto* viewMenu = addMenu(tr("보기"));
        alignAll_ = viewMenu->addAction(tr("전체 패널 표시 줄 정렬")); alignAll_->setCheckable(true);
        alignAll_->setChecked(settings.Value("view/alignAllPanes").toBool()); alignAll_->setEnabled(false);
        alignAll_->setToolTip(tr("BASE·RESULT를 포함한 모든 패널을 맞춥니다. RESULT 편집 후 다시 계산하며 표시 여백은 복사·저장 내용에 포함되지 않습니다."));
        connect(alignAll_, &QAction::toggled, this, [this](bool Enabled) {
            Preferences{}.SetValue("view/alignAllPanes", Enabled);
            if (!busy()) { rebuildMultiAlignment(); updateMerge(); }
        });
        auto* encodingMenu = addMenu(tr("인코딩"));
        for (int role = 0; role < 3; ++role)
        {
            auto* menu = encodingMenu->addMenu(role == 2 ? tr("FILE 3 / BASE") : tr("FILE %1").arg(role + 1)); encodingMenus_[std::size_t(role)] = menu;
            auto* group = new QActionGroup(menu);
            for (const auto& codec : {QString("auto"), QString("UTF-8"), QString("UTF-16LE"), QString("UTF-16BE"), QString("CP949")})
            {
                auto* action = menu->addAction(codec == "auto" ? tr("자동 (BOM / UTF-8)") : codec);
                action->setCheckable(true); group->addAction(action); action->setData(role);
                action->setObjectName(QString("encoding%1_%2").arg(role + 1).arg(codec));
                action->setProperty("codec", codec); encodingActions_.push_back(action);
                connect(action, &QAction::triggered, this, [this, role, codec] {
                    if (busy()) return;
                    request_.inputEncodings_[role] = codec; start(true);
                });
            }
        }
        alignRows_ = viewMenu->addAction(tr("왼쪽·오른쪽 표시 줄 정렬")); alignRows_->setCheckable(true);
        alignRows_->setChecked(settings.Value("view/alignSourceRows").toBool()); alignRows_->setEnabled(false);
        alignRows_->setToolTip(tr("두 원본의 대응 줄을 빈 여백으로 맞춥니다. 여백은 복사하거나 저장하는 텍스트에 포함되지 않습니다."));
        connect(alignRows_, &QAction::toggled, this, [this](bool Enabled) {
            Preferences{}.SetValue("view/alignSourceRows", Enabled);
            if (scroll_ && !busy()) { scroll_->SetAligned(Enabled); overview_->SetAligned(Enabled); }
        });
        syncScroll_ = viewMenu->addAction(tr("왼쪽·오른쪽 스크롤 동기화")); syncScroll_->setCheckable(true);
        syncScroll_->setChecked(settings.Value("view/synchronizeSources").toBool()); syncScroll_->setEnabled(false);
        syncScroll_->setToolTip(tr("첫 번째와 두 번째 원본 패널의 대응 줄과 가로 위치를 함께 이동합니다."));
        connect(syncScroll_, &QAction::toggled, this, [this](bool Enabled) {
            Preferences{}.SetValue("view/synchronizeSources", Enabled);
            if (scroll_)
            {
                scroll_->SetEnabled(Enabled && !busy() && !multi_);
                if (Enabled && !multi_) scroll_->Synchronize(editors_[currentPair()->inputs_[1]]->hasFocus() ? 1 : 0);
            }
            if (multi_) multi_->SetEnabled(Enabled && !busy());
        });
        inlineHighlights_ = viewMenu->addAction(tr("줄 내부 차이 강조")); inlineHighlights_->setCheckable(true);
        inlineHighlights_->setChecked(settings.Value("view/inlineHighlights").toBool());
        inlineHighlights_->setToolTip(tr("선택한 두 원본의 변경 줄을 순서대로 짝지어 동일한 단어·식별자를 먼저 대응시키고, 나머지는 문자 묶음 단위로 차이를 표시합니다. 결합 문자와 이모지 내부는 나누지 않습니다. 긴 줄은 줄 단위 표시를 유지합니다."));
        connect(inlineHighlights_, &QAction::toggled, this, [this](bool Enabled) {
            Preferences{}.SetValue("view/inlineHighlights", Enabled); applyInlineHighlights();
        });
        auto* syntaxMenu = viewMenu->addMenu(tr("구문 강조")); syntaxMenu->menuAction()->setObjectName("syntaxMenu");
        auto* syntaxGroup = new QActionGroup(syntaxMenu);
        for (const auto& id : QStringList{"auto"} + CompareSyntaxChoices())
        {
            auto* action = syntaxMenu->addAction(id == "auto" ? tr("자동 (확장자·첫 줄)") : id == "none" ? tr("일반 텍스트") : CompareLanguageById(id).label_);
            action->setCheckable(true); action->setObjectName("syntax_" + id); action->setData(id); syntaxGroup->addAction(action); syntaxActions_.push_back(action);
            connect(action, &QAction::triggered, this, [this, id] { if (busy()) syncSyntaxActions(); else applySyntax(id); });
        }
        if (request_.syntax_ != "auto" && !CompareSyntaxChoices().contains(request_.syntax_)) request_.syntax_ = "auto";
        syncSyntaxActions();
        showOverview_ = viewMenu->addAction(tr("차이 개요 막대")); showOverview_->setCheckable(true);
        showOverview_->setChecked(settings.Value("view/overview").toBool()); showOverview_->setEnabled(false);
        connect(showOverview_, &QAction::toggled, this, [this](bool Enabled) {
            // Hiding the focused bar must not focus the change list: its first
            // current-item event would navigate and replace source selections.
            if (!Enabled && overview_->hasFocus()) overview_->FocusSource();
            Preferences{}.SetValue("view/overview", Enabled); overview_->setVisible(Enabled && scroll_);
            if (extensionView_) extensionView_->SetOverviewVisible(Enabled);
        });
        // Theme: follow HyperCommander (default) or override light/dark here. "Dark" keeps its name and toggle;
        // turning either choice off means light.
        auto* product = viewMenu->addAction(tr("본체 테마 따르기")); product->setObjectName("productTheme"); product->setCheckable(true);
        auto* dark = viewMenu->addAction(tr("Dark")); dark->setObjectName("darkTheme"); dark->setCheckable(true);
        syncThemeActions();
        connect(product, &QAction::toggled, this, [this](bool Value) { themeMode_ = Value ? "product" : "light"; syncThemeActions(); applyAppearance(); saveAppearance(); });
        connect(dark, &QAction::toggled, this, [this](bool Value) { themeMode_ = Value ? "dark" : "light"; syncThemeActions(); applyAppearance(); saveAppearance(); });
        for (const auto& role : {QString("ui"), QString("list"), QString("text")})
            viewMenu->addAction(role.toUpper() + tr(" 글꼴"), this, [this, role] { chooseFont(role); })
                ->setProperty(fm::style::kMenuIconProperty, QStringLiteral("font"));
        auto* settingsAction = viewMenu->addAction(tr("설정…"), this, &CompareWindow::showSettings);
        settingsAction->setObjectName("openCompareSettings");
        tools->addSeparator(); tools->addAction(settingsAction);
        const auto icon = [this](QAction* Action, QStyle::StandardPixmap Symbol) {
            Action->setProperty("compareIcon", int(Symbol));
            Action->setIcon(style()->standardIcon(Symbol)); Action->setIconVisibleInMenu(true);
        };
        icon(Unresolved, QStyle::SP_MessageBoxWarning);
        icon(openFiles_, QStyle::SP_FileIcon); icon(openFolders_, QStyle::SP_DirOpenIcon);
        icon(threeFolders, QStyle::SP_DirOpenIcon); icon(compareAgain, QStyle::SP_BrowserReload);
        icon(reintegrate_, QStyle::SP_BrowserReload); icon(cancel_, QStyle::SP_BrowserStop);
        for (auto* action : {save_, saveWork_, exportDecisions_, exportReport_}) icon(action, QStyle::SP_DialogSaveButton);
        for (auto* action : {loadWork_, importDecisions_}) icon(action, QStyle::SP_DialogOpenButton);
        for (auto* action : {recoveryAction_, recoverWork_}) icon(action, QStyle::SP_DialogResetButton);
        icon(gitSetup, QStyle::SP_FileLinkIcon); icon(settingsAction, QStyle::SP_FileDialogDetailedView);
        icon(undo_, QStyle::SP_ArrowBack); icon(redo_, QStyle::SP_ArrowForward);
        icon(previous, QStyle::SP_ArrowUp); icon(next, QStyle::SP_ArrowDown);
        icon(wholeActions_[0], QStyle::SP_ArrowLeft); icon(wholeActions_[1], QStyle::SP_ArrowRight);
        icon(wholeActions_[2], QStyle::SP_DialogApplyButton);
        const QStyle::StandardPixmap blockIcons[]{QStyle::SP_ArrowLeft, QStyle::SP_ArrowRight, QStyle::SP_ArrowUp,
            QStyle::SP_ArrowForward, QStyle::SP_ArrowBack, QStyle::SP_TrashIcon, QStyle::SP_DialogApplyButton};
        for (qsizetype i = 0; i < blockActions_.size(); ++i) icon(blockActions_[i], blockIcons[i]);
        for (auto* action : findActions_) icon(action, QStyle::SP_FileDialogContentsView);
        for (auto* action : viewMenu->actions()) if (!action->isSeparator() && action->icon().isNull()) icon(action, QStyle::SP_FileDialogDetailedView);
        for (auto* action : encodingActions_) icon(action, QStyle::SP_FileDialogInfoView);
        state_ = new QLabel(this); statusBar()->addWidget(state_);
        state_->setObjectName("compareStatus"); state_->setTextFormat(Qt::PlainText);
        auto *Meter = new QWidget(this);
        auto *Line = new QHBoxLayout(Meter);
        Line->setContentsMargins(10, 0, 0, 0);
        Line->setSpacing(8);
        auto *Progress = new fm::ui::ProgressBar(Meter);
        Progress->setObjectName("compareRemoteProgress");
        Progress->setThickness(fm::ui::ProgressBar::ThinBar);
        Progress->setFixedWidth(120);
        Progress->setRange(0, 100);
        Line->addWidget(Progress);
        auto *Percent = new QLabel(Meter);
        Line->addWidget(Percent);
        connect(Progress, &QProgressBar::valueChanged, Percent, [Percent](int Value) {
            Percent->setText(QString::number(Value) + '%');
        });
        statusBar()->addWidget(Meter);
        statusBar()->addWidget(new QWidget(this), 1);
        Meter->hide();
        auto *Stats = directory_->findChild<QLabel *>("compareRemoteStats");
        statusBar()->addPermanentWidget(Stats);
        Stats->hide();
        inlineStatus_ = new QLabel(this); inlineStatus_->setObjectName("compareInlineStatus");
        inlineStatus_->setToolTip(tr("일부 변경 줄은 문자 강조 계산 한도를 넘었습니다. 해당 줄의 줄 단위 차이 표시와 비교·병합 결과는 유지됩니다."));
        statusBar()->addPermanentWidget(inlineStatus_); inlineStatus_->hide();
        alignmentStatus_ = new QLabel(this); alignmentStatus_->setObjectName("alignmentStatus");
        statusBar()->addPermanentWidget(alignmentStatus_); alignmentStatus_->hide();
        directoryPump_.setSingleShot(true);
        connect(&directoryPump_, &QTimer::timeout, this, &CompareWindow::drainDirectory);
        directoryTimer_.setInterval(30);
        connect(&directoryTimer_, &QTimer::timeout, this, [this] {
            if (closing_) return;
            if (request_.progress_ && !canceled_->load()) {
                const auto Text = BinaryProgressText(request_.progress_->Read());
                if (!Text.isEmpty()) state_->setText(Text);
                if (request_.binaryProgress_) if (auto Preview = request_.binaryProgress_->Take()) {
                    if (hexPreview_) hexPreview_->SetComparison(std::move(Preview));
                    else {
                        delete extensionView_;
                        hexPreview_ = new HexCompareView(request_, std::move(Preview), centralWidget());
                        extensionView_ = hexPreview_;
                        // The prefix page can outlive the comparison worker.
                        // Whichever finishes last must retry a deferred close.
                        hexPreview_->stateChanged_ = [this] {
                            if (closing_ && !busy()) QTimer::singleShot(0, this, [this] { if (closing_) close(); });
                        };
                        auto* Layout = qobject_cast<QSplitter*>(centralWidget());
                        Layout->addWidget(hexPreview_);
                        sources_->hide(); details_->hide(); directory_->hide(); hexPreview_->show();
                        Layout->setSizes({0, 0, 0, 700});
                        applyAppearance(); updateMerge();
                    }
                }
            }
            if (request_.preview_ && !canceled_->load()) if (auto preview = request_.preview_->Take()) {
                if (!comparisonPreview_) {
                    tracePhase("preview");
                    comparisonPreview_ = new ComparisonPreviewView(request_, centralWidget());
                    auto* layout = qobject_cast<QSplitter*>(centralWidget());
                    layout->addWidget(comparisonPreview_);
                    if (extensionView_) extensionView_->hide();
                    sources_->hide(); details_->hide(); directory_->hide(); comparisonPreview_->show();
                    QList<int> sizes(layout->count(), 0); sizes.back() = 700; layout->setSizes(sizes);
                }
                comparisonPreview_->Apply(*preview, textFont_);
            }
        });
        connect(&watcher_, &QFutureWatcher<Result>::finished, this, [this] {
            awaitingResult_ = false;
            tracePhase("worker-done");
            finishing_ = true;
            finishComparison();
        });
        connect(&workWatcher_, &QFutureWatcher<WorkTransfer>::finished, this, [this] {
            cancel_->setEnabled(false); if (output_) output_->send(SCI_SETREADONLY, 0);
            auto transfer = workWatcher_.result();
            if (transfer.loading_ && transfer.error_.isEmpty() && canceled_->load()) transfer.error_ = "Canceled";
            if (transfer.error_.isEmpty() && !closing_)
            {
                try
                {
                    if (transfer.loading_)
                        merge_->RestoreWork(transfer.file_.work_.text_, transfer.file_.work_.state_, transfer.file_.work_.reviewRequired_);
                    // Restyle only: recomparing here would replace the restore status and its review state.
                    if (transfer.loading_ && !transfer.decisions_ && !transfer.file_.work_.syntax_.isEmpty() && transfer.file_.work_.syntax_ != request_.syntax_)
                        applySyntax(transfer.file_.work_.syntax_, false);
                    if (!transfer.decisions_) { workPath_ = transfer.path_; workExpected_ = transfer.file_.expected_; }
                }
                catch (const std::exception& error) { transfer.error_ = QString::fromUtf8(error.what()); }
            }
            updateMerge();
            if (!transfer.error_.isEmpty()) state_->setText(tr("작업 파일 처리 중단: ") + hc::ui::ErrorText(transfer.error_));
            else if (transfer.loading_) state_->setText(transfer.file_.work_.reviewRequired_ ? tr("작업 복원 완료 — 전체 재검토 필요 · 실행 취소로 이전 RESULT 복원 가능") : tr("작업 복원 완료 — 실행 취소로 이전 RESULT 복원 가능"));
            else state_->setText(transfer.file_.warnings_.isEmpty() && transfer.file_.recovery_.isEmpty() ?
                tr("작업 파일 저장 완료 — RESULT 저장 상태 유지") : tr("작업 파일 저장 완료 — 정리·파일 변경 확인 필요"));
            if (transfer.decisions_)
            {
                if (transfer.error_ == "DecisionWorkNotRepresentable" || transfer.error_ == "DecisionStringLimit")
                    state_->setText(tr("결정 계획으로 보존할 수 없는 편집 내용이 있습니다. 작업 저장을 사용하십시오."));
                else if (transfer.error_ == "DecisionWorkReviewRequired") state_->setText(tr("전체 재검토를 완료한 뒤 결정 계획을 내보내십시오. 현재 내용은 작업 저장으로 보존할 수 있습니다."));
                else if (!transfer.error_.isEmpty()) state_->setText(tr("결정 계획 처리 중단: ") + hc::ui::ErrorText(transfer.error_));
                else if (transfer.loading_) state_->setText(tr("결정 계획 적용 완료 — 실행 취소 가능 · RESULT 저장 필요"));
                else state_->setText(transfer.file_.warnings_.isEmpty() && transfer.file_.recovery_.isEmpty() ?
                    tr("결정 계획 내보내기 완료 — RESULT 저장 상태 유지") : tr("결정 계획 저장 완료 — 정리·파일 변경 확인 필요"));
            }
            state_->setToolTip(CompareDisplay(transfer.path_) + '\n' + QString::fromUtf8(QJsonDocument(QJsonObject{
                {"warnings", transfer.file_.warnings_}, {"recovery", transfer.file_.recovery_}}).toJson()));
            if (closing_) close();
        });
        connect(&reportWatcher_, &QFutureWatcher<ReportTransfer>::finished, this, [this] {
            cancel_->setEnabled(false); const auto transfer = reportWatcher_.result(); updateMerge();
            if (!transfer.error_.isEmpty()) state_->setText(tr("보고서 저장 중단: ") + hc::ui::ErrorText(transfer.error_));
            else state_->setText(transfer.file_.warnings_.isEmpty() && transfer.file_.recovery_.isEmpty() ? tr("비교 보고서 저장 완료") : tr("보고서 저장 완료 — 정리 확인 필요"));
            state_->setToolTip(CompareDisplay(transfer.path_) + '\n' + QString::fromUtf8(QJsonDocument(QJsonObject{
                {"warnings", transfer.file_.warnings_}, {"recovery", transfer.file_.recovery_}}).toJson()));
            if (closing_) close();
        });
        connect(changes_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* Item) {
            if (!Item || editors_.size() < 2 || result_.operation_.startsWith("directory")) return;
            selectBlock(); if (merge_) updateMerge();
        });
        applyAppearance();
        setupInputEditing();
        setupReview();
        {
            // 메뉴 단색 그림(시안 cp-02 · cp-03 · cp-04 · cp-m-05). fm::ui::Menu 가 메뉴에서만 쓰고 액션 아이콘(도구 모음과
            // 함께 쓰는 QStyle 표준 아이콘)은 그대로다. 시안에서 그림이 없는 항목(체크 · 라디오 · 하위 메뉴 머리 · 다음/이전/
            // 모두 찾기 · 책갈피 · 내보내기 형식 등)은 빈 키로 메뉴에서 액션 아이콘을 숨긴다.
            const auto menuIcon = [](QAction* Action, const char* Key) {
                if (Action) Action->setProperty(fm::style::kMenuIconProperty, QString::fromLatin1(Key));
            };
            for (auto* action : {HexOpen, HexCurrent}) menuIcon(action, "hex");
            for (auto* action : {openFolders_, threeFolders, loadWork_, importDecisions_}) menuIcon(action, "folder");
            for (auto* action : {save_, exportReport_, saveWork_, exportDecisions_}) menuIcon(action, "save");
            for (auto* action : inputSaveActions_) menuIcon(action, "save");
            for (auto* action : {recoveryAction_, recoverWork_}) menuIcon(action, "reset");
            menuIcon(openFiles_, "file"); menuIcon(gitSetup, "git"); menuIcon(undo_, "undo"); menuIcon(redo_, "redo");
            menuIcon(find, "find"); menuIcon(settingsAction, "gear");
            // 검토 메뉴(compareReview · compareExchange)의 항목은 이름으로
            const QHash<QString, const char*> named{{"openReview", "review"}, {"reviewTable", "table"}, {"saveSession", "save"}, {"openSession", "folder"}};
            std::function<void(QMenu*)> settle = [&](QMenu* Menu) {
                for (auto* action : Menu->actions()) {
                    if (action->isSeparator()) continue;
                    if (!action->property(fm::style::kMenuIconProperty).isValid())
                        action->setProperty(fm::style::kMenuIconProperty, QString::fromLatin1(named.value(action->objectName(), "")));
                    if (action->menu()) settle(action->menu());
                }
            };
            for (auto* root : menuBar()->actions()) if (root->menu()) settle(root->menu());
        }
        for (const auto& binding : {std::pair<QObject*, const char*>{previous, "navigate.previous"}, {next, "navigate.next"},
            {find, "find.open"}, {findNext, "find.next"}, {findPrevious, "find.previous"}, {findAll, "find.all"},
            {save_, "file.save"}, {saveWork_, "work.save"}, {loadWork_, "work.open"}, {undo_, "edit.undo"}, {redo_, "edit.redo"},
            {openFiles_, "file.open"}, {openFolders_, "directory.open"}, {compareAgain, "compare.again"}, {cancel_, "compare.cancel"},
            {alignAll_, "view.alignAll"}, {alignRows_, "view.alignRows"}, {syncScroll_, "view.sync"},
            {inlineHighlights_, "view.inline"}, {showOverview_, "view.overview"}, {settingsAction, "app.settings"}})
            BindCompareCommand(binding.first, binding.second);
        const char* blockIds[]{"merge.left", "merge.right", "merge.base", "merge.leftRight", "merge.rightLeft", "merge.omit", "merge.manual"};
        for (int i = 0; i < blockActions_.size(); ++i) BindCompareCommand(blockActions_[i], blockIds[i]);
        for (auto* action : syntaxActions_) BindCompareCommand(action, "view.syntax." + action->data().toString());
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] {
            // A notification observes the process theme; it must not select a competing window's scheme.
            QTimer::singleShot(0, this, [this] { if (!refreshing_) applyAppearance(false); });
        });
        // Product title bar above the menu bar, as in HyperCommander's main window. The bar leaves the layout
        // before setMenuWidget, so QMainWindow keeps it; menuBar() must not be called after this point.
        if (!parentWidget()) {
            auto* bar = menuBar();
            auto* header = new QWidget(this); header->setObjectName("compareHeader");
            auto* headerLayout = new QVBoxLayout(header); headerLayout->setContentsMargins(0, 0, 0, 0); headerLayout->setSpacing(0);
            headerLayout->addWidget(new fm::ui::WindowChrome(this, header));
            bar->setParent(header); headerLayout->addWidget(bar);
            setMenuWidget(header);
        }
        for (auto* action : inputSaveActions_) icon(action, QStyle::SP_DialogSaveButton);
        for (const auto& entry : {std::pair{"compareFindPrevious", QStyle::SP_ArrowUp},
            std::pair{"compareFindNext", QStyle::SP_ArrowDown}, std::pair{"compareFindAll", QStyle::SP_FileDialogContentsView},
            std::pair{"compareFindClose", QStyle::SP_DialogCloseButton}})
            if (auto* button = find_->findChild<QToolButton*>(entry.first))
            { button->setIcon(style()->standardIcon(entry.second)); button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); }
        if (!request_.file1_.isEmpty()) QTimer::singleShot(0, this, [this] { if (!canceled_->load()) { notifyEqual_ = true; start(); } });
        else state_->setText(tr("파일 열기 또는 -file1/-file2로 비교를 시작하십시오."));
    }
    void CompareWindow::drainDirectory()
    {
        if (!request_.directoryProgress_ || closing_) return;
        QElapsedTimer Slice; Slice.start();
        do
        {
            auto progress = request_.directoryProgress_->Take(128);
            if (!progress) break;
            if (!directoryStreaming_)
            {
                tracePhase("first-rows");
                directory_->BeginComparison(request_); directoryStreaming_ = true;
                sources_->hide(); details_->hide(); directory_->show(); updateMerge();
            }
            if (progress->phase_ == "validate") tracePhase("validate");
            directory_->ApplyProgress(*progress);
            if (!canceled_->load() && (RemotePath(request_.file1_) || RemotePath(request_.file2_))) {
                auto *Bar = findChild<QProgressBar *>("compareRemoteProgress");
                Bar->parentWidget()->setVisible(progress->total_ > 0 && progress->phase_ == "compare");
                if (progress->total_ > 0) Bar->setValue(qRound(100.0 * progress->processed_ / progress->total_));
                state_->setText(tr("비교 중 · 차이 %1개 · 충돌 %2개").arg(directory_->Differences()).arg(directory_->Conflicts()));
            } else if (!canceled_->load()) state_->setText(progress->phase_ == "scan" ? tr("폴더 열거 중 — 발견 %1개").arg(progress->processed_) :
                progress->phase_ == "compare" ? tr("파일 내용 비교 중 — %1 / %2").arg(progress->processed_).arg(progress->total_) : tr("디렉터리 변경 여부 재확인 중…"));
        } while (Slice.elapsed() < 6);
        if (request_.directoryProgress_->HasRows()) directoryPump_.start(1);
    }
    void CompareWindow::finishComparison()
    {
        directoryPump_.stop();
        drainDirectory();
        if (directoryPump_.isActive()) {
            directoryPump_.stop();
            QTimer::singleShot(1, this, [this] { finishComparison(); });
            return;
        }
        directoryTimer_.stop(); directoryStreaming_ = false;
        findChild<QProgressBar *>("compareRemoteProgress")->parentWidget()->hide();
        if (request_.directoryProgress_) request_.directoryProgress_->ready_ = {};
        request_.binaryProgress_.reset();
        request_.preview_.reset();
        finishing_ = false;
        if (refreshing_ || saving_) cancel_->setEnabled(false);
        if (refreshing_)
        {
            refreshing_ = false; refresh(watcher_.result());
            if (closing_) close();
            return;
        }
        // Queued marker slices must never address the next pair through old panes.
        if (!saving_) ++decorationGeneration_;
        result_ = watcher_.result();
        if (saving_)
        {
            saving_ = false;
            if (output_) output_->send(SCI_SETREADONLY, 0);
            updateMerge();
            if (result_.exitCode_ == 0)
            {
                if (merge_) merge_->MarkSaved();
                dirty_ = false; exitCode_ = 0;
                state_->setText(result_.warnings_.isEmpty() && result_.recovery_.isEmpty() ? tr("저장 완료") : tr("저장 완료 — 임시 파일 정리 확인 필요"));
                state_->setToolTip(QString::fromUtf8(QJsonDocument(result_.Json()).toJson()));
            }
            else { exitCode_ = 2; state_->setText(tr("저장 실패: ") + hc::ui::ErrorText(result_.error_)); }
            state_->setToolTip(QString::fromUtf8(QJsonDocument(result_.Json()).toJson()));
            if (closing_) close();
            return;
        }
        if (closing_) { close(); return; }
        finishing_ = true;
        cancel_->setEnabled(true);
        prepareEditors();
    }
    void CompareWindow::prepareEditors()
    {
        if (closing_ || canceled_->load())
        {
            qDeleteAll(prepared_); prepared_.clear(); loadingOffset_ = 0;
            editorReservation_.reset();
            result_.completion_ = "Canceled"; result_.error_ = "Canceled"; result_.exitCode_ = 3;
        }
        else try
        {
            if (result_.completion_ == "Complete" && !result_.largeText_ && result_.extension_.isEmpty()
                && !result_.inputs_.isEmpty() && !result_.operation_.startsWith("directory"))
            {
                if (!editorReservation_)
                {
                    Budget Native;
                    ConfigureMemoryBudget(Native, request_.memoryMiB_);
                    std::uint64_t Bytes = 1024 * 1024;
                    const auto Count = [&](const QByteArray& Text, int Side) {
                        const auto& Pair = result_.pairViews_[0];
                        const auto Lines = Side < 2 && Pair && Pair->alignment_ ? Pair->alignment_->LineCount(Side)
                            : CountLines({Text.constData(), std::size_t(Text.size())}, Native);
                        Bytes += std::uint64_t(Text.size()) * 8 + Lines * 128;
                    };
                    for (int Side = 0; Side < result_.inputs_.size(); ++Side) Count(result_.inputs_.at(Side).utf8_, Side);
                    if (request_.mode_ == "merge") Count(result_.error_ == "DecisionsRequired" ? result_.inputs_.at(0).utf8_ : result_.output_, 3);
                    editorReservation_ = ProcessControllerMemory()->ReserveController(Bytes);
                }
                const auto& Inputs = std::as_const(result_.inputs_);
                if (std::any_of(Inputs.begin(), Inputs.end(), [](const auto& Item) { return Item.utf8_.size() >= 1024 * 1024; }))
                {
                    QElapsedTimer Slice; Slice.start();
                    while (prepared_.size() < Inputs.size() || loadingOffset_)
                    {
                        if (!loadingOffset_)
                        {
                            auto* Editor = new BoundedEditor(this, request_.memoryMiB_, 16 * 1024 * 1024);
                            Editor->hide(); prepared_.append(Editor);
                            Editor->send(SCI_SETCODEPAGE, SC_CP_UTF8);
                            Editor->send(SCI_SETUNDOCOLLECTION, 0);
                            Editor->send(SCI_ALLOCATE, Inputs.at(prepared_.size() - 1).utf8_.size());
                        }
                        const auto& Text = Inputs.at(prepared_.size() - 1).utf8_;
                        auto End = std::min(Text.size(), loadingOffset_ + 256 * 1024);
                        while (End < Text.size() && (uchar(Text.at(End)) & 0xc0) == 0x80) --End;
                        auto* Editor = prepared_.last();
                        Editor->send(SCI_APPENDTEXT, End - loadingOffset_, reinterpret_cast<sptr_t>(Text.constData() + loadingOffset_));
                        if (Editor->send(SCI_GETLENGTH) != End) throw Failure("EditorSizeLimit");
                        loadingOffset_ = End == Text.size() ? 0 : End;
                        if (!loadingOffset_) Editor->send(SCI_SETUNDOCOLLECTION, 1);
                        if (Slice.elapsed() >= 6)
                        {
                            QTimer::singleShot(0, this, [this] { prepareEditors(); });
                            return;
                        }
                    }
                    tracePhase("editors-loaded");
                }
            }
        }
        catch (const std::exception& Error)
        {
            qDeleteAll(prepared_); prepared_.clear(); loadingOffset_ = 0;
            editorReservation_.reset(); finishing_ = false; cancel_->setEnabled(false);
            result_.completion_ = "Failed"; result_.error_ = QString::fromUtf8(Error.what());
            notifyEqual_ = false;
            updateMerge();
            exitCode_ = 2; state_->setText(tr("화면 구성 중단 — 입력은 보존됨: %1").arg(hc::ui::ErrorText(result_.error_)));
            return;
        }
        finishing_ = false; cancel_->setEnabled(false);
        if (closing_) { close(); return; }
        const bool Notify = std::exchange(notifyEqual_, false);
        try {
            display();
            tracePhase("model-ready");
            if (Notify && !canceled_->load() && exitCode_ == 0 && result_.completion_ == "Complete"
                && (result_.outcome_ == "Equal" || result_.outcome_ == "Equivalent")) {
                auto* Dialog = new hc::ui::MessageDialog(QMessageBox::Information, tr("비교 완료"),
                    result_.directoryLevel_ == "metadata" ? tr("크기·시각 일치 / 내용 미확인 · 내용 확인으로 바이트를 비교하세요.") :
                    result_.textComparison_["encodingOnly"].toBool() ? tr("내용 동일 · 바이트 다름 (인코딩/BOM)") : tr("현재 비교 기준에서 모든 항목이 동일합니다."), QMessageBox::Ok, this);
                Dialog->setAttribute(Qt::WA_DeleteOnClose);
                Dialog->TranslateStandardButtons();
                Dialog->open();
            }
        }
        catch (const std::exception& error) {
            result_.error_ = QString::fromUtf8(error.what()); exitCode_ = 2;
            state_->setText(tr("화면 구성 중단 — 입력은 보존됨: %1").arg(hc::ui::ErrorText(result_.error_)));
        }
        editorReservation_.reset();
        qDeleteAll(prepared_); prepared_.clear();
    }
    CompareWindow::~CompareWindow() { if (traceId_) qApp->removeEventFilter(this); sourceEditing_ = false; bufferTimer_.stop(); if (bufferCanceled_) bufferCanceled_->store(true); bufferWatcher_.waitForFinished(); inputSaveWatcher_.waitForFinished(); canceled_->store(true); watcher_.waitForFinished(); workWatcher_.waitForFinished(); reportWatcher_.waitForFinished(); delete multi_; multi_ = nullptr; }
    void CompareWindow::openDirectories(bool Three)
    {
        if (busy()) return;
        if (dirty_ && hc::ui::MessageDialog::question(this, tr("수정 결과"), tr("저장하지 않은 결과를 버리고 디렉터리를 여시겠습니까?")) != QMessageBox::Yes) return;
        const auto left = QFileDialog::getExistingDirectory(this, tr("왼쪽 디렉터리")); if (left.isEmpty()) return;
        const auto right = QFileDialog::getExistingDirectory(this, tr("오른쪽 디렉터리")); if (right.isEmpty()) return;
        const auto third = Three ? QFileDialog::getExistingDirectory(this, tr("FILE 3 디렉터리(BASE 아님)")) : QString{}; if (Three && third.isEmpty()) return;
        Request request; request.readOnlyInputs_ = request_.readOnlyInputs_; request.mode_ = "directory"; request.timeoutMs_ = 0; request.directory_.level_ = Preferences{}.Value("directory/level").toString(); request.file1_ = left; request.file2_ = right; request.file3_ = third; request_ = request; dirty_ = false; notifyEqual_ = true; start();
    }
    void CompareWindow::openInputs()
    {
        if (busy()) return;
        if (dirty_ && hc::ui::MessageDialog::question(this, tr("수정 결과"), tr("저장하지 않은 결과를 버리고 파일을 여시겠습니까?")) != QMessageBox::Yes) return;
        const auto left = QFileDialog::getOpenFileName(this, tr("왼쪽 파일")); if (left.isEmpty()) return;
        const auto right = QFileDialog::getOpenFileName(this, tr("오른쪽 파일")); if (right.isEmpty()) return;
        Request Next;
        Next.theme_ = themeMode_; Next.memoryMiB_ = request_.memoryMiB_;
        Next.readOnlyInputs_ = request_.readOnlyInputs_;
        request_ = std::move(Next);
        request_.file1_ = left; request_.file2_ = right;
        request_.output_.clear(); request_.timeoutMs_ = 60000; request_.allowMissingInputs_ = {}; request_.mode_ = "compare"; notifyEqual_ = true; start();
    }
    void CompareWindow::tracePhase(const char* Phase) const
    {
        if (traceId_) qInfo("HyperCompare id=%llu phase=%s elapsed_us=%lld", traceId_, Phase, elapsed_.nsecsElapsed() / 1000);
    }
    bool CompareWindow::eventFilter(QObject* Watched, QEvent* Event)
    {
        if (tracePaint_ && Watched == this && Event->type() == QEvent::Paint) {
            tracePaint_ = false; tracePhase("paint");
        }
        if (traceInput_ && (Event->type() == QEvent::KeyPress || Event->type() == QEvent::Wheel ||
                            Event->type() == QEvent::MouseButtonPress)) {
            if (auto* Target = qobject_cast<QWidget*>(Watched); Target && Target->window() == this) {
                traceInput_ = false; tracePhase("input");
            }
        }
        if (errorBanner_ && Watched == centralWidget() && (Event->type() == QEvent::Resize || Event->type() == QEvent::Move)) placeErrorBanner();
        return QMainWindow::eventFilter(Watched, Event);
    }
    void CompareWindow::placeErrorBanner()
    {
        if (!errorBanner_) return;
        // 비교 영역 맨 위(도구 모음 바로 아래)에 폭 전체, 높이는 글 줄 바꿈에 맞춘다. 실패하면 아래 칸은 비어 있다.
        // 창의 자식으로 둔다 — 가운데 위젯(QSplitter)의 자식이 되면 분할 칸으로 끼어든다.
        auto* Central = centralWidget(); if (!Central) return;
        const int Width = Central->width();
        const int Height = std::max(errorBanner_->minimumSizeHint().height(), errorBanner_->hasHeightForWidth() ? errorBanner_->heightForWidth(Width) : errorBanner_->sizeHint().height());
        errorBanner_->setGeometry(QRect(Central->mapTo(this, QPoint()), QSize(Width, Height))); errorBanner_->raise();
        // 실패 머리 줄은 띠 아래에서 시작한다(띠는 비교 영역 위를 덮는다). 띠를 닫으면 제자리로.
        const int Top = errorBanner_->isVisible() ? std::max(0, errorBanner_->geometry().bottom() + 1 - panes_->mapTo(this, QPoint()).y()) : 0;
        for (const auto& Header : std::as_const(failureHeaders_))
            if (Header && Header->layout()) Header->layout()->setContentsMargins(2, 2 + Top, 2, 2);
    }
    void CompareWindow::showCompareError()
    {
        // 실패한 입력: 없는 파일은 경로로, 읽기 · 해석 실패는 읽어 낸 입력 수로 고른다(FILE 1 부터 차례로 읽는다).
        const QStringList Paths{request_.file1_, request_.file2_, !request_.base_.isEmpty() ? request_.base_ : request_.file3_};
        const auto& Code = result_.error_;
        const auto Presented = hc::ui::DescribeError(Code);
        errorSide_ = 0;
        if (Code.contains("missing") || Code.contains("not-found") || Presented.kind_ == hc::ui::ErrorKind::NotFound) {
            for (int Index = 0; Index < 3; ++Index) if (!Paths[Index].isEmpty() && !QFileInfo::exists(Paths[Index])) { errorSide_ = Index + 1; break; }
        } else if (result_.inputs_.size() < 3 && !Paths.value(int(result_.inputs_.size())).isEmpty()) errorSide_ = int(result_.inputs_.size()) + 1;
        const auto Path = errorSide_ ? Paths[errorSide_ - 1] : request_.file1_;
        const auto Screen = hc::ui::DescribeCompareScreen(Code, errorSide_, errorSide_ ? Path : QString());
        if (!errorBanner_) {
            errorBanner_ = new fm::ui::ErrorPanel(fm::ui::ErrorPanel::Inline, this); errorBanner_->setObjectName("compareError");
            errorBanner_->setActionsAtEnd(true); errorBanner_->setEdgeLines(Qt::BottomEdge); errorBanner_->setClosable(true);
            connect(errorBanner_, &fm::ui::ErrorPanel::closeRequested, this, [this] { errorBanner_->hide(); placeErrorBanner(); });
            connect(errorBanner_, &fm::ui::ErrorPanel::actionTriggered, this, [this](const QString& Id) {
                // 이미 있는 동작만: 다시 비교 · 파일 열기 · 현재 파일을 Hex로 비교 · 인코딩 메뉴(실패한 쪽).
                if (Id == "again") { if (auto* Again = findChild<QAction*>("compareAgain"); Again && Again->isEnabled()) Again->trigger(); }
                else if (Id == "open") openFiles_->trigger();
                else if (Id == "hex") { if (auto* Hex = findChild<QAction*>("compareCurrentHex")) Hex->trigger(); }
                else if (Id == "encoding" && errorSide_ > 0) {
                    if (auto* Menu = encodingMenus_[std::size_t(errorSide_ - 1)]; Menu && errorBanner_->action("encoding"))
                        Menu->popup(errorBanner_->action("encoding")->mapToGlobal(QPoint(0, errorBanner_->action("encoding")->height())));
                }
            });
            centralWidget()->installEventFilter(this);
        }
        hc::ui::ApplyErrorScreen(errorBanner_, Screen); errorBanner_->setDetailsExpanded(false);
        errorBanner_->clearActions();
        if (Screen.kind_ == hc::ui::ErrorKind::NotFound) {
            errorBanner_->addAction("open", tr("다른 파일 선택…"), fm::ui::ErrorPanel::Primary);
            errorBanner_->addAction("again", tr("다시 비교"));
        } else if (Code.startsWith("document-decode")) {
            if (!request_.file2_.isEmpty()) errorBanner_->addAction("hex", tr("Hex로 비교"), fm::ui::ErrorPanel::Primary);
            if (errorSide_ > 0) errorBanner_->addAction("encoding", tr("인코딩 선택…"));
            errorBanner_->addAction("again", tr("다시 비교"));
        } else errorBanner_->addAction("again", tr("다시 비교"), fm::ui::ErrorPanel::Primary);
        // FILE 머리 줄(시안 er-20 · er-21): 비교 결과가 없어도 입력마다 머리 칸을 두고 실패한 쪽은 오류색 짧은 문구,
        // 다른 쪽은 이미 읽은 정보(인코딩 · BOM) 또는 형식 · 크기. 본문 칸은 비워 둔다 — 보기를 만들지 않고 머리만(표시 전용).
        failureHeaders_.clear();
        if (!result_.operation_.startsWith("directory") && !directory_->Streaming()) {
            const auto Danger = fm::style::themeColorsFor(this)[fm::style::Token::Danger].name();
            const auto Short = Screen.kind_ == hc::ui::ErrorKind::NotFound ? tr("찾을 수 없음") : Screen.kind_ == hc::ui::ErrorKind::InvalidInput
                || Screen.kind_ == hc::ui::ErrorKind::AccessDenied ? tr("읽기 실패") : tr("비교 실패");
            for (int Index = 0; Index < 3; ++Index) {
                const auto Path = Paths[Index]; if (Path.isEmpty()) continue;
                const auto Title = Index == 2 && !request_.base_.isEmpty() ? QStringLiteral("BASE") : request_.mode_ == "merge"
                    ? QString(Index == 0 ? "LEFT" : "RIGHT") : QStringLiteral("FILE %1").arg(Index + 1);
                auto* Pane = new QWidget(panes_); Pane->setObjectName(QStringLiteral("compareFailureHeader_%1").arg(Index + 1));
                auto* Box = new QVBoxLayout(Pane); Box->setContentsMargins(2, 2, 2, 2);
                auto* Name = new QLabel(Title + " — " + (RemotePath(Path) ? CompareDisplay(Path).section('/', -1) : QFileInfo(Path).fileName()), Pane); Name->setTextFormat(Qt::PlainText);
                Name->setToolTip(CompareDisplay(Path)); Name->setMinimumWidth(0); Name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                QStringList Facts;
                // 원격 경로는 크기 · 존재를 묻지 않는다(응답 없는 서버에서 창이 멈추지 않게).
                const bool Remote = Path.startsWith("\\\\") || Path.startsWith("//");
                const QFileInfo Info(Path);
                const bool Exists = !Remote && Info.exists();
                if (Index < result_.inputs_.size()) Facts << QString("%1 · %2").arg(result_.inputs_[Index].encoding_, result_.inputs_[Index].bom_ ? tr("BOM 있음") : tr("BOM 없음"));
                else if (Exists && !Info.suffix().isEmpty()) Facts << Info.suffix().toUpper();
                if (Exists) Facts << QLocale().formattedDataSize(Info.size(), 2, QLocale::DataSizeTraditionalFormat);
                const bool Failed = Index + 1 == errorSide_;
                auto* FactsLabel = new QLabel(Pane); FactsLabel->setObjectName(QStringLiteral("compareFailureFormat_%1").arg(Index + 1));
                FactsLabel->setTextFormat(Qt::RichText);
                // 정상 비교의 머리 줄(addPane)처럼 글 길이가 칸 폭을 정하지 않게 — 칸 나눔은 아래에서 1:1.
                FactsLabel->setMinimumWidth(0); FactsLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                QStringList Shown; if (Failed) Shown << QStringLiteral("<span style=\"color:%1\">%2</span>").arg(Danger, Short.toHtmlEscaped());
                for (const auto& Fact : std::as_const(Facts)) Shown << Fact.toHtmlEscaped();
                FactsLabel->setText(Shown.join(QStringLiteral(" · ")));
                FactsLabel->setAccessibleName((Failed ? QStringList{Short} + Facts : Facts).join(QStringLiteral(" · ")));
                Box->addWidget(Name); Box->addWidget(FactsLabel); Box->addStretch(1);
                panes_->addWidget(Pane); Pane->setMinimumWidth(120);
                failureHeaders_.append(Pane);
            }
            // 정상 비교와 같은 칸 나눔(display: 모든 칸 1).
            if (!failureHeaders_.isEmpty()) { QList<int> Widths; for (int Index = 0; Index < panes_->count(); ++Index) Widths.push_back(1); panes_->setSizes(Widths); }
        }
        errorBanner_->show(); placeErrorBanner();
        // 상태 줄은 한 줄 요약(시안 .sbar "비교하지 않음 · FILE 1을 찾을 수 없음"), 코드는 띠의 세부 정보와 도구 설명에만.
        const auto Side = errorSide_ ? QStringLiteral("FILE %1").arg(errorSide_) : tr("입력");
        const auto Short = Screen.kind_ == hc::ui::ErrorKind::NotFound ? tr("%1 찾을 수 없음").arg(hc::ui::WithObject(Side))
            : Screen.kind_ == hc::ui::ErrorKind::InvalidInput ? tr("%1 읽을 수 없음").arg(hc::ui::WithObject(Side)) : Screen.title_;
        state_->setText(tr("비교하지 않음 · %1").arg(Short)); state_->setToolTip(Screen.summary_);
    }
    void CompareWindow::start(bool Preserve, bool Reintegrate)
    {
        if (busy() || request_.file1_.isEmpty()) return;
        QStringList Ids;
        for (const auto &Path : {request_.file1_, request_.file2_, request_.file3_, request_.base_, request_.output_}) {
            if (!RemotePath(Path)) continue;
            auto At = remote::Parse(Path, CompareCharset(Path));
            if (!At) { state_->setText(CompareRemoteError("name.invalid")); exitCode_ = 2; return; }
            if (Path.startsWith("sftp:")) Ids.append(Path.section('/', 2, 2));
        }
        if (request_.mode_ == "directory" && (RemotePath(request_.file1_) || RemotePath(request_.file2_)))
            setWindowTitle(tr("%1 ↔ %2 — 폴더 비교 — HyperCompare").arg(CompareDisplay(request_.file1_), CompareDisplay(request_.file2_)));
        Ids.removeDuplicates();
        openConnections(Ids, Preserve, Reintegrate);
    }

    void CompareWindow::openConnections(QStringList Ids, bool Preserve, bool Reintegrate)
    {
        if (!Ids.isEmpty()) {
            const auto Client = CompareClient();
            const auto Ticket = Client->Submit({"open", Ids.takeFirst()});
            opening_ = Ticket.id_;
            cancel_->setEnabled(true);
            state_->setText(tr("연결 중…"));
            remote::ui::Watch(this, Client, Ticket, CompareProfiles(), [this, Ids, Preserve, Reintegrate](const remote::Frame &Reply) {
                opening_ = 0;
                cancel_->setEnabled(false);
                if (closing_) { close(); return; }
                if (Reply.kind_ != remote::Kind::Response) {
                    const auto Error = remote::Error::Parse(Reply.Fields());
                    state_->setText(CompareRemoteError(Error ? Error->code_ : "link.failed"));
                    exitCode_ = 2;
                    return;
                }
                openConnections(Ids, Preserve, Reintegrate);
            });
            return;
        }
        if (Preserve && extensionView_ && extensionView_->Dirty()) { state_->setText(tr("수정한 작업본을 먼저 저장하거나 실행 취소하십시오.")); return; }
        if (Preserve) if (auto* large = dynamic_cast<LargeTextView*>(extensionView_); large && large->Dirty()) {
            state_->setText(tr("대용량 편집 내용을 보존했습니다. 양쪽 파일을 저장한 뒤 다시 비교하십시오.")); return;
        }
        if (qEnvironmentVariableIsSet("HC_COMPARE_TIMINGS")) {
            static std::atomic<quint64> Next{0};
            traceId_ = ++Next; elapsed_.start(); tracePhase("requested");
            traceInput_ = tracePaint_ = true; qApp->installEventFilter(this);
        }
        if (extensionView_) extensionView_->setEnabled(false);
        if (Preserve && sourceEditing_ && dirty_) { invalidateInputComparison(); return; }
        sourceEditing_ = false; bufferTimer_.stop(); ++bufferGeneration_; if (bufferCanceled_) bufferCanceled_->store(true);
        canceled_ = std::make_shared<std::atomic_bool>(false);
        if (!sourceDocuments_) sourceDocuments_ = std::make_shared<SourceDocuments>();
        request_.sourceDocuments_ = sourceDocuments_;
        request_.archivePasswordPrompt_ = [owner = QPointer<CompareWindow>(this)](int Side, int Depth, const Budget& Limits) {
            auto reply = std::make_shared<std::promise<QString>>(); auto future = reply->get_future(); auto aborted = std::make_shared<std::atomic_bool>(false);
            if (!owner) return QString{};
            QMetaObject::invokeMethod(owner.data(), [owner, Side, Depth, reply, aborted] {
                if (!owner || aborted->load()) { reply->set_value(QString{}); return; }
                hc::ui::InputDialog dialog; dialog.setWindowModality(Qt::ApplicationModal); dialog.setWindowTitle(tr("압축 암호")); dialog.setLabelText(tr("%1 · 중첩 단계 %2 암호").arg(Side ? "RIGHT" : "LEFT").arg(Depth)); dialog.setTextEchoMode(QLineEdit::Password);
                QTimer timer; QObject::connect(&timer, &QTimer::timeout, &dialog, [&] { if (!owner || aborted->load()) dialog.reject(); }); timer.start(30);
                reply->set_value(dialog.exec() == QDialog::Accepted ? dialog.textValue() : QString{});
            }, Qt::QueuedConnection);
            while (future.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) { if (!owner || (Limits.canceled_ && Limits.canceled_->load()) || std::chrono::steady_clock::now() >= Limits.deadline_) { aborted->store(true); return QString{}; } }
            return future.get();
        };
        request_.progress_ = std::make_shared<ComparisonProgress>();
        request_.binaryProgress_ = std::make_shared<BinaryProgressChannel>();
        auto Caption = font();
        if (RemotePath(request_.file1_) || RemotePath(request_.file2_)) Caption.setPixelSize(12);
        state_->setFont(Caption);
        findChild<QProgressBar *>("compareRemoteProgress")->parentWidget()->setFont(Caption);
        request_.directoryProgress_ = std::make_shared<DirectoryProgressChannel>();
        request_.directoryProgress_->traceId_ = traceId_;
        const QStringList Roots{request_.file1_, request_.file2_, request_.file3_, request_.base_};
        request_.directoryProgress_->caseSensitive_ = std::any_of(Roots.cbegin(), Roots.cend(), [](const auto &Root) { return Root.startsWith("sftp:", Qt::CaseInsensitive); });
        request_.directoryProgress_->ready_ = [this, Channel = std::weak_ptr(request_.directoryProgress_)] {
            QMetaObject::invokeMethod(this, [this, Channel] {
                if (!closing_ && !finishing_ && watcher_.isRunning() && Channel.lock() == request_.directoryProgress_ && !directoryPump_.isActive())
                    directoryPump_.start(0);
            }, Qt::QueuedConnection);
        };
        directoryStreaming_ = false; directoryTimer_.start();
        refreshing_ = Preserve && merge_;
        request_.preview_ = refreshing_ ? nullptr : std::make_shared<ComparisonPreviewChannel>();
        if (!refreshing_) { dirty_ = false; exitCode_ = 3; }
        save_->setEnabled(false); state_->setText(tr("비교 중…"));
        findChild<QLabel *>("compareRemoteStats")->hide();
        cancel_->setEnabled(true);
        for (auto* editor : editors_) editor->send(SCI_SETREADONLY, 1);
        if (output_) output_->send(SCI_SETREADONLY, 1);
        awaitingResult_ = true;
        if (refreshing_)
            watcher_.setFuture(QtConcurrent::run([input = request_, previous = result_, states = merge_->Model().State(),
                bytes = std::size_t(output_->send(SCI_GETLENGTH)), manual = Reintegrate ? std::optional<QByteArray>(contents(output_)) : std::nullopt,
                cancel = canceled_] { return Recompare(input, previous, states, bytes, cancel, manual); }));
        else watcher_.setFuture(QtConcurrent::run([input = request_, cancel = canceled_] { return Execute(input, cancel, false); }));
        updateMerge();
    }
    void CompareWindow::refresh(Result Value)
    {
        output_->send(SCI_SETREADONLY, 0);
        if (Value.completion_ != "Complete")
        {
            updateMerge(); state_->setText(Value.error_ == "ReintegrationRequiresBase" ? tr("재통합 보류 — BASE 없는 비교에서 새 좌우 내용이 다릅니다. 현재 RESULT를 보존했습니다.") : Value.error_ == "ReintegrationConflict" ? tr("재통합 보류 — 수동 수정과 원본 변경이 겹칩니다. 현재 RESULT와 실행 취소 이력을 보존했습니다.") : tr("재비교 중단 — RESULT 보존: ") + hc::ui::ErrorText(Value.error_)); return;
        }
        const bool changed = Value.inputsChanged_ || Value.reintegratedText_.has_value();
        std::vector<std::shared_ptr<void>> editorAdmissions;
        if (changed) {
            try {
                // Admit every source refresh and RESULT restoration before changing
                // result identity, panes, decision metadata or existing Undo.
                for (qsizetype i = 0; i < Value.inputs_.size(); ++i)
                    if (const auto* bounded = dynamic_cast<BoundedEditor*>(editors_[i]))
                        editorAdmissions.push_back(bounded->BeginEdit(std::uint64_t(Value.inputs_[i].utf8_.size()),
                            std::uint64_t(editors_[i]->send(SCI_GETLENGTH)), false, false, true));
                if (Value.reintegratedText_)
                    if (const auto* bounded = dynamic_cast<BoundedEditor*>(output_))
                        editorAdmissions.push_back(bounded->BeginEdit(std::uint64_t(Value.reintegratedText_->size()),
                            std::uint64_t(output_->send(SCI_GETLENGTH))));
            } catch (const std::exception& error) {
                updateMerge(); state_->setText(tr("재비교 중단 — 문서·실행 취소·병합 상태 보존: %1").arg(QString::fromUtf8(error.what()))); return;
            }
        }
        auto reintegrated = std::move(Value.reintegratedText_); Value.reintegratedText_.reset(); result_ = std::move(Value);
        updateFormats();
        semantic_->SetResult(result_.semantic_, !request_.base_.isEmpty());
        details_->setTabVisible(1, !result_.semantic_["pairs"].toArray().isEmpty()); applyFunctionMarks();
        if (changed)
        {
            delete multi_; multi_ = nullptr;
            if (scroll_) { scroll_->SetEnabled(false); scroll_->ClearPadding(); }
            for (qsizetype i = 0; i < result_.inputs_.size(); ++i)
            {
                auto* editor = editors_[i]; editor->send(SCI_SETREADONLY, 0);
                editor->send(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(result_.inputs_[i].utf8_.constData()));
                editor->send(SCI_EMPTYUNDOBUFFER); editor->send(SCI_SETSAVEPOINT); editor->send(SCI_SETREADONLY, 1);
                ClearCompareMarks(editor);
            }
            // Rebuild rows before the controller emits changed_ with the new plan.
            applyPairView();
            showBlocks(); merge_->Refresh(result_.plan_);
            if (reintegrated) merge_->RestoreWork(*reintegrated, result_.plan_->initial_, true);
            rebuildGutters(); rebuildMultiAlignment(); applyAppearance();
        }
        updateMerge();
        if (reintegrated) state_->setText(tr("원본 변경 재통합 완료 — 전체 재검토 필요 · 실행 취소로 이전 RESULT 복원 가능"));
        else if (!changed) state_->setText(tr("입력 내용 동일 — RESULT·Undo·해결 상태 보존"));
    }
    void CompareWindow::showBlocks()
    {
        const QSignalBlocker blocker(changes_); changes_->clear();
        for (const auto& block : result_.plan_->blocks_)
        {
            auto* item = new QTreeWidgetItem(changes_, {QString::number(block.id_), QString::number(block.leftLine_ + 1), QString::number(block.rightLine_ + 1)});
            item->setData(0, Qt::UserRole, qulonglong(block.id_));
            if (result_.plan_->hasBase_) item->setText(0, QString::number(block.id_) + (block.automatic_ ? tr(" · 자동 구간") : tr(" · 충돌 구간")));
        }
        if (changes_->topLevelItemCount()) changes_->setCurrentItem(changes_->topLevelItem(0));
    }
    ScintillaEditBase* CompareWindow::addPane(const QString& Title, const QString& Path, const QByteArray& Text, bool ReadOnly, const CompareLanguage& Language)
    {
        auto* pane = new QWidget(panes_); auto* box = new QVBoxLayout(pane); box->setContentsMargins(2, 2, 2, 2);
        auto* label = new QLabel(Title + " — " + (RemotePath(Path) ? CompareDisplay(Path).section('/', -1) : QFileInfo(Path).fileName()), pane); label->setTextFormat(Qt::PlainText); label->setToolTip(CompareDisplay(Path));
        label->setMinimumWidth(0); label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); box->addWidget(label);
        auto* labels = new QHBoxLayout; labels->setContentsMargins(0, 0, 0, 0); box->addLayout(labels);
        auto* format = new QLabel(pane); format->setObjectName("format_" + Title);
        format->setTextFormat(Qt::PlainText); labels->addWidget(format, 1); formatLabels_.push_back(format);
        auto* function = new QLabel(pane); function->setObjectName("function_" + Title); function->setTextFormat(Qt::PlainText);
        function->setAlignment(Qt::AlignRight | Qt::AlignVCenter); labels->addWidget(function); functionLabels_.push_back(function);
        const bool Prepared = !prepared_.isEmpty();
        auto* editor = Prepared ? static_cast<BoundedEditor*>(prepared_.takeFirst()) : new BoundedEditor(pane, request_.memoryMiB_, Title == "RESULT" ? 32 * 1024 * 1024 : 16 * 1024 * 1024); editor->setObjectName(Title); box->addWidget(editor); editors_.push_back(editor);
        panes_->addWidget(pane); pane->setMinimumWidth(120);
        editor->send(SCI_SETCODEPAGE, SC_CP_UTF8); editor->send(SCI_SETWRAPMODE, SC_WRAP_NONE);
        editor->send(SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER); editor->send(SCI_SETMARGINWIDTHN, 0, 56);
        editor->send(SCI_SETMARGINTYPEN, 1, SC_MARGIN_SYMBOL); editor->send(SCI_SETMARGINMASKN, 1, 1 << 16);
        editor->send(SCI_SETMARGINWIDTHN, 1, 13);
        if (!Prepared) editor->send(SCI_SETTEXT, 0, reinterpret_cast<sptr_t>(Text.constData()));
        else editor->show();
        editor->send(SCI_EMPTYUNDOBUFFER);
        editor->send(SCI_SETSAVEPOINT); editor->send(SCI_SETREADONLY, ReadOnly);
        setPaneLanguage(editor, Language);
        editor->send(SCI_MARKERDEFINE, 8, SC_MARK_BACKGROUND);
        editor->EnableProtection();
        connect(editor, &ScintillaEditBase::updateUi, this, [this, editor](Scintilla::Update Updated) {
            if (int(Updated) & SC_UPDATE_SELECTION) updateCurrentFunction(editor);
        });
        editor->blocked_ = [this](const QString& Error) {
            QTimer::singleShot(0, this, [this, Error] { state_->setText(tr("편집 중단 — 내용과 실행 취소 이력 보존: %1").arg(Error)); });
        };
        return editor;
    }
    CompareLanguageResolver CompareWindow::paneLanguages() const
    {
        QStringList paths; QList<QByteArray> heads;
        for (const auto& input : result_.inputs_) { paths.append(input.path_); heads.append(input.utf8_); }
        return ResolveCompareLanguages(paths, heads, request_.syntax_);
    }
    void CompareWindow::setPaneLanguage(ScintillaEditBase* Editor, const CompareLanguage& Language)
    {
        auto* lexer = CreateCompareLexer(Language);
        Editor->setProperty("compareLexerId", lexer ? lexer->GetIdentifier() : 0); Editor->setProperty("compareLanguage", Language.id_);
        Editor->send(SCI_SETILEXER, 0, reinterpret_cast<sptr_t>(lexer));
    }
    void CompareWindow::syncSyntaxActions()
    { for (auto* action : syntaxActions_) { const QSignalBlocker block(action); action->setChecked(action->data().toString() == request_.syntax_); } }
    void CompareWindow::applySyntax(const QString& Override, bool Reanalyze)
    {
        request_.syntax_ = Override; syncSyntaxActions();
        if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) { large->SetSyntax(Override); return; }
        if (editors_.isEmpty() || result_.inputs_.isEmpty()) return;
        const auto languages = paneLanguages();
        for (qsizetype i = 0; i < editors_.size(); ++i)
        {
            if (editors_[i] == output_) setPaneLanguage(output_, languages(request_.output_, result_.output_));
            else if (i < result_.inputs_.size()) setPaneLanguage(editors_[i], languages(result_.inputs_[i].path_, result_.inputs_[i].utf8_));
        }
        applyAppearance(false); updateFormats(); updateInputState();
        // Structure analysis follows the chosen language. Editable inputs recompare from
        // their buffers; a merge recompares while preserving RESULT and its Undo.
        if (!Reanalyze || request_.semantic_ == "off") return;
        if (sourceEditing_) invalidateInputComparison();
        else if (merge_) start(true);
    }
    void CompareWindow::applyFunctionMarks()
    {
        const auto documents = result_.semantic_["documents"].toArray();
        const auto color = CompareColor("syntaxDefinition", dark_);
        for (qsizetype i = 0; i < editors_.size(); ++i)
        {
            auto* editor = editors_[i];
            const auto current = editor->send(SCI_GETINDICATORCURRENT), value = editor->send(SCI_GETINDICATORVALUE);
            editor->send(SCI_SETINDICATORCURRENT, functionNameIndicator); editor->send(SCI_INDICATORCLEARRANGE, 0, editor->send(SCI_GETLENGTH));
            editor->send(SCI_INDICSETSTYLE, functionNameIndicator, INDIC_TEXTFORE);
            editor->send(SCI_INDICSETFORE, functionNameIndicator, color.red() | (color.green() << 8) | (color.blue() << 16));
            // Python names already style as DEFNAME; positions are stale while an edit is pending.
            const bool python = editor->property("compareLanguage").toString() == "python";
            if (editor != output_ && i < documents.size() && !python && !sourcePending_)
            {
                editor->send(SCI_SETINDICATORVALUE, 1);
                const auto length = editor->send(SCI_GETLENGTH);
                for (const auto& item : documents[i].toObject()["functions"].toArray())
                {
                    const auto function = item.toObject(); const auto begin = function["nameBegin"].toInteger(-1), end = function["nameEnd"].toInteger(-1);
                    if (begin >= 0 && begin < end && end <= length) editor->send(SCI_INDICATORFILLRANGE, uptr_t(begin), sptr_t(end - begin));
                }
            }
            editor->send(SCI_SETINDICATORCURRENT, current); editor->send(SCI_SETINDICATORVALUE, value);
            updateCurrentFunction(editor);
        }
    }
    void CompareWindow::updateCurrentFunction(ScintillaEditBase* Editor)
    {
        const auto index = editors_.indexOf(Editor);
        if (index < 0 || index >= functionLabels_.size()) return;
        auto* label = functionLabels_[index]; const auto documents = result_.semantic_["documents"].toArray();
        if (Editor == output_ || index >= documents.size() || sourcePending_) { label->clear(); return; }
        const auto functions = documents[index].toObject()["functions"].toArray();
        const auto line = int(Editor->send(SCI_LINEFROMPOSITION, Editor->send(SCI_GETCURRENTPOS)));
        // Functions are reported in document order and do not nest.
        const auto at = std::upper_bound(functions.begin(), functions.end(), line, [](int Line, const QJsonValue& Value) { return Line < Value.toObject()["line"].toInt(); });
        const auto inside = at != functions.begin() && (at - 1)->toObject()["endLine"].toInt() >= line;
        label->setText(inside ? tr("함수 %1").arg((at - 1)->toObject()["name"].toString()) : QString{});
        label->setToolTip(label->text());
    }
    void CompareWindow::display()
    {
        std::unique_ptr<ComparisonPreviewView> Preview(std::exchange(comparisonPreview_, nullptr));
        ++decorationGeneration_;
        static_cast<ChangeRows*>(virtualChanges_->model())->SetPair({});
        details_->setTabVisible(0, true); details_->setTabVisible(2, false);
        sourceEditing_ = false; sourcePending_ = false; bufferTimer_.stop(); ++bufferGeneration_;
        if (bufferCanceled_) bufferCanceled_->store(true);
        save_->setText(tr("결과 저장"));
        delete directoryMerge_; directoryMerge_.clear();
        auto* HexPreview = std::exchange(hexPreview_, nullptr);
        if (!HexPreview || !result_.binary_ || result_.completion_ != "Complete") {
            delete extensionView_; extensionView_ = nullptr; HexPreview = nullptr;
        }
        if (result_.operation_ != "compare3") pairIndex_ = 0;
        { const QSignalBlocker blocker(pairSelector_); pairSelector_->setCurrentIndex(pairIndex_); }
        const bool directoryResult = result_.operation_.startsWith("directory") || directory_->Streaming();
        if (!directoryResult) { directory_->hide(); sources_->show(); details_->show(); }
        semantic_->SetResult(result_.semantic_, !request_.base_.isEmpty());
        details_->setTabVisible(1, !result_.semantic_["pairs"].toArray().isEmpty());
        if (!directoryResult) directory_->SetComparison({}, {});
        workPath_.clear(); workExpected_.reset();
        find_->SetEditors({});
        overview_->SetSession(nullptr, nullptr, {}); overview_->hide();
        for (auto* gutter : gutters_) delete gutter; gutters_.clear();
        delete multi_; multi_ = nullptr; alignmentStatus_->hide();
        delete scroll_; scroll_ = nullptr;
        delete merge_; merge_ = nullptr; output_ = nullptr; editors_.clear(); formatLabels_.clear(); functionLabels_.clear(); changes_->clear();
        inlineStatus_->hide(); inlineHighlights_->setEnabled(false);
        changes_->setHeaderLabels({tr("차이 / 경로"), tr("왼쪽"), tr("오른쪽"), tr("해결")});
        while (panes_->count()) delete panes_->widget(0);
        exitCode_ = result_.exitCode_; unresolved_ = !result_.merged_.conflicts_.empty() || result_.error_ == "DecisionsRequired";
        if (result_.completion_ != "Complete") {
            directory_->EndProgress(); updateMerge();
            // 취소는 오류가 아니다 — 상태 줄 안내만. 실패는 오류 화면.
            if (result_.completion_ == "Canceled") { if (errorBanner_) errorBanner_->hide(); state_->setText(hc::ui::ErrorText(result_.error_)); } else showCompareError();
            return;
        }
        if (errorBanner_) errorBanner_->hide();
        state_->setToolTip({});
        if (result_.largeText_) {
            LargeTextView* view = result_.largeText_->session_->documents_.size() >= 3
                ? new LargeTextMultiView(request_, result_.largeText_, centralWidget())
                : new LargeTextView(request_, result_.largeText_, centralWidget()); extensionView_ = view;
            qobject_cast<QSplitter*>(centralWidget())->addWidget(view); sources_->hide(); details_->hide(); directory_->hide(); view->show();
            view->stateChanged_ = [this, view, internal = view->stateChanged_] {
                if (internal) internal(); dirty_ = view->Dirty(); exitCode_ = view->ExitCode();
                if (view->Syntax() != request_.syntax_) { request_.syntax_ = view->Syntax(); syncSyntaxActions(); }
                updateMerge(); if (closing_ && !view->Busy()) QTimer::singleShot(0, this, [this] { close(); });
            };
            state_->setText(tr("대용량 텍스트 — 부분 로딩 편집·병합")); applyAppearance(); updateMerge(); return;
        }
        if (!result_.extension_.isEmpty())
        {
            try
            {
                if (result_.binary_) {
                    auto* View = HexPreview ? HexPreview : new HexCompareView(request_, result_.binary_, centralWidget());
                    extensionView_ = View;
                    View->progressChanged_ = [this](const QString& Text) { state_->setText(Text); };
                    View->openComparison_ = [](Request Input) { auto* Window = new CompareWindow(std::move(Input)); Window->setAttribute(Qt::WA_DeleteOnClose); Window->show(); };
                    View->stateChanged_ = [this, View] {
                        if (!View->Comparison()->pending_) {
                            dirty_ = View->Dirty(); result_.binary_ = View->Comparison(); exitCode_ = result_.binary_->changeCount_ ? 1 : 0;
                        }
                        updateMerge();
                        if (closing_ && !View->Busy()) QTimer::singleShot(0, this, [this] { close(); });
                    };
                    if (HexPreview) View->SetComparison(result_.binary_);
                } else if (result_.archive_) {
                    auto* view = new ArchiveCompareView(request_, result_.archive_, centralWidget()); extensionView_ = view;
                    view->stateChanged_ = [this, view] { dirty_ = view->Dirty(); request_ = view->Input(); exitCode_ = dirty_ ? 3 : result_.exitCode_; updateMerge(); if (closing_ && !view->Busy()) QTimer::singleShot(0, this, [this] { close(); }); };
                    view->open_ = [](Request Input, QString Title) { auto* window = new CompareWindow(std::move(Input)); window->setWindowTitle(Title); window->setAttribute(Qt::WA_DeleteOnClose); window->show(); };
                } else extensionView_ = CreateExtensionView(result_.extension_, {request_.file1_, request_.file2_}, centralWidget());
                auto* layout = qobject_cast<QSplitter*>(centralWidget()); layout->addWidget(extensionView_);
                sources_->hide(); details_->hide(); directory_->hide(); extensionView_->show();
                layout->setSizes({0, 0, 0, 700}); state_->setText(tr("비교 — %1").arg(result_.outcome_));
            }
            catch (const std::exception& error) { exitCode_ = 2; state_->setText(QString::fromUtf8(error.what())); }
            applyAppearance(); updateMerge(); return;
        }
        if (result_.operation_.startsWith("directory"))
        {
            tracePhase("tree-finalize");
            directory_->SetComparison(request_, result_); tracePhase("tree-ready"); sources_->hide(); details_->hide(); directory_->show();
            if (request_.mode_ == "directory-merge" && result_.directoryComplete_)
            {
                auto* dialog = new DirectoryMergeDialog(request_, result_, this); directoryMerge_ = dialog; exitCode_ = 3;
                dialog->statusChanged_ = [this](int Code) { exitCode_ = Code; if (closing_) QTimer::singleShot(0, this, [this] { close(); }); };
                dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->show();
                dialog->Prepare(request_.output_, request_.mirror_, request_.overwrite_);
            }
        }
        else
        {
            const auto languages = paneLanguages();
            for (int i = 0; i < result_.inputs_.size(); ++i)
            {
                const auto& input = result_.inputs_[i];
                const auto name = i == 2 && !request_.base_.isEmpty() ? "BASE" : request_.mode_ == "merge" ?
                    QString(i == 0 ? "LEFT" : "RIGHT") : QString("FILE %1").arg(i + 1);
                addPane(name, input.path_, input.utf8_, true, languages(input.path_, input.utf8_));
            }
            tracePhase("panes");
            applyPairView(); tracePhase("pair");
            if (request_.mode_ == "merge")
            {
                const auto initial = result_.error_ == "DecisionsRequired" ? result_.inputs_[0].utf8_ : result_.output_;
                output_ = addPane("RESULT", request_.output_, initial, false, languages(request_.output_, initial)); save_->setEnabled(true);
                changes_->clear();
                merge_ = new MergeController(output_, result_.plan_, this);
                merge_->changed_ = [this] { updateMerge(); };
                showBlocks();
            }
        }
        updatePairVisibility();
        state_->setText(QString("%1 — %2, conflicts: %3").arg(result_.operation_, result_.outcome_).arg(result_.merged_.conflicts_.size()));
        if (result_.textComparison_["encodingOnly"].toBool())
            state_->setText(tr("내용 동일 · 바이트 다름 (인코딩/BOM)"));
        updateFormats();
        if (result_.operation_.startsWith("directory"))
        {
            state_->setText((result_.directoryComplete_ ? ((RemotePath(request_.file1_) || RemotePath(request_.file2_)) ? tr("비교 완료 · 차이 %1개 · 충돌 %2개") : tr("디렉터리 비교 — 차이 %1개 · 충돌 %2개")) : tr("디렉터리 일부 비교 — 확인한 차이 %1개 · 충돌 %2개")).arg(directory_->Differences()).arg(directory_->Conflicts()));
        }
        if (request_.mode_ == "merge") exitCode_ = 3;
        bindInputEditors();
        rebuildGutters();
        rebuildMultiAlignment();
        QList<int> widths; for (int i = 0; i < panes_->count(); ++i) widths.push_back(1);
        panes_->setSizes(widths);
        auto* layout = qobject_cast<QSplitter*>(centralWidget()); layout->setSizes({560, 140});
        find_->SetEditors(editors_);
        applyAppearance();
        updateMerge();
        if (Preview && !editors_.isEmpty()) {
            if (scroll_) scroll_->SetEnabled(false);
            Preview->Restore(editors_);
            if (scroll_) scroll_->SetEnabled(syncScroll_->isChecked() && !multi_);
        }
        restoreReview();
    }
    void CompareWindow::applyPairView()
    {
        updatePairVisibility();
        delete multi_; multi_ = nullptr;
        semantic_->SetPair(pairIndex_);
        overview_->SetSession(nullptr, nullptr, {});
        if (scroll_) { scroll_->SetEnabled(false); scroll_->ClearPadding(); delete scroll_; scroll_ = nullptr; }
        for (auto* editor : editors_) ClearCompareMarks(editor);
        const auto* pair = currentPair(); if (!pair) return;
        auto* first = editors_[pair->inputs_[0]]; auto* second = editors_[pair->inputs_[1]];
        const QSignalBlocker blocker(changes_);
        if (!merge_)
        {
            changes_->clear();
            changes_->setHeaderLabels({tr("차이"), first->objectName(), second->objectName(), tr("해결")});
        }
        const bool Virtual = request_.mode_ != "merge" && pair->changes_.size() >= 512;
        static_cast<ChangeRows*>(virtualChanges_->model())->SetPair(Virtual ? result_.pairViews_[pairIndex_] : nullptr);
        const bool ShowChanges = details_->currentIndex() != 1;
        details_->setTabVisible(Virtual ? 2 : 0, true);
        details_->setTabVisible(Virtual ? 0 : 2, false);
        if (ShowChanges) details_->setCurrentIndex(Virtual ? 2 : 0);
        if (!Virtual && request_.mode_ != "merge") for (std::size_t i = 0; i < pair->changes_.size(); ++i)
        {
            const auto& edit = pair->changes_[i];
            if (!merge_)
            {
                auto* item = new QTreeWidgetItem(changes_, {QString::number(i + 1), QString::number(edit.begin_ + 1), QString::number(edit.otherBegin_ + 1)});
                item->setData(1, Qt::UserRole, qulonglong(edit.begin_)); item->setData(2, Qt::UserRole, qulonglong(edit.otherBegin_));
            }
        }
        markChanges(++decorationGeneration_, 0, 0);
        scroll_ = new ScrollSynchronizer(first, second, pair->alignment_, this);
        scroll_->SetAligned(alignRows_->isChecked()); overview_->SetAligned(alignRows_->isChecked());
        overview_->SetSourceNumbers(unsigned(pair->inputs_[0] + 1), unsigned(pair->inputs_[1] + 1));
        overview_->SetSession(first, second, pair->alignment_);
        overview_->SetDocuments(pair->overview_);
        // Include initial insertion gaps without changing caret/selection bytes.
        first->send(SCI_SETFIRSTVISIBLELINE, 0); second->send(SCI_SETFIRSTVISIBLELINE, 0);
        syncScroll_->setToolTip(tr("%1 / %2의 대응 줄과 가로 위치를 함께 이동합니다.").arg(first->objectName(), second->objectName()));
    }
    void CompareWindow::markChanges(std::uint64_t Generation, std::size_t Change, std::size_t Offset)
    {
        if (Generation != decorationGeneration_) return;
        const auto* Pair = currentPair();
        if (!Pair) return;
        QElapsedTimer Slice; Slice.start();
        for (; Change < Pair->changes_.size(); ++Change, Offset = 0)
        {
            const auto& Edit = Pair->changes_[Change];
            const auto Marker = CompareEditMarker(Edit.begin_, Edit.end_, Edit.otherBegin_, Edit.otherEnd_);
            const auto Left = Edit.end_ - Edit.begin_;
            const auto Total = Left + Edit.otherEnd_ - Edit.otherBegin_;
            while (Offset < Total)
            {
                const auto Side = Offset < Left ? 0 : 1;
                const auto Line = Side ? Edit.otherBegin_ + Offset - Left : Edit.begin_ + Offset;
                editors_[Pair->inputs_[Side]]->send(SCI_MARKERADD, Line, Marker);
                if ((++Offset % 128 == 0 || Offset == Total) && Slice.elapsed() >= 4)
                {
                    QTimer::singleShot(0, this, [this, Generation, Change, Offset] { markChanges(Generation, Change, Offset); });
                    return;
                }
            }
        }
    }
    void CompareWindow::selectVirtualChange(int Row)
    {
        const auto* Pair = currentPair();
        if (busy() || !Pair || Row < 0 || std::size_t(Row) >= Pair->changes_.size()) return;
        const auto& Change = Pair->changes_[Row];
        if (multi_ && multi_->Ready()) multi_->Reveal(editors_[Pair->inputs_[0]], Change.begin_);
        else if (scroll_) scroll_->Reveal(Change.begin_, Change.otherBegin_);
    }
    void CompareWindow::rebuildMultiAlignment()
    {
        delete multi_; multi_ = nullptr;
        if (!currentPair() || !scroll_) { updateAlignmentView(); return; }
        scroll_->SetEnabled(false); scroll_->ClearPadding();
        if (alignAll_->isChecked() && editors_.size() >= 3)
        {
            scroll_->SetAligned(false);
            auto ordered = editors_;
            if (!request_.base_.isEmpty()) ordered.swapItemsAt(0, 2);
            multi_ = new MultiPaneAlignment(ordered, this, request_.memoryMiB_);
            multi_->SetEnabled(syncScroll_->isChecked() && !busy());
            multi_->changed_ = [this] { updateAlignmentView(); };
        }
        else
        {
            // ClearPadding does not change the synchronizer's mode bit.
            scroll_->SetAligned(false); scroll_->SetAligned(alignRows_->isChecked());
            scroll_->SetEnabled(syncScroll_->isChecked() && !busy());
        }
        updateAlignmentView();
    }
    void CompareWindow::updateAlignmentView()
    {
        const auto* pair = currentPair();
        if (!pair || editors_.size() < 2) { alignmentStatus_->hide(); return; }
        auto* left = editors_[pair->inputs_[0]]; auto* right = editors_[pair->inputs_[1]];
        const auto map = multi_ ? multi_->Pair(left, right) : pair->alignment_;
        overview_->SetSession(left, right, map ? map : pair->alignment_);
        overview_->SetDocuments(pair->overview_);
        overview_->SetAligned(multi_ ? multi_->Ready() : alignRows_->isChecked());
        alignmentStatus_->setVisible(multi_ && !multi_->Ready());
        if (multi_)
        {
            alignmentStatus_->setText(multi_->Error().isEmpty() ? tr("전체 정렬 계산 중") : tr("전체 정렬 보류"));
            alignmentStatus_->setToolTip(multi_->Error().isEmpty() ? tr("편집 내용과 Undo는 유지됩니다.") : tr("계산 한도로 개별 패널 표시를 유지합니다. 전체 패널 정렬을 껐다 켜서 다시 시도할 수 있습니다.\n") + multi_->Error());
        }
        applyInlineHighlights();
        for (auto* gutter : gutters_) gutter->Refresh();
    }
    void CompareWindow::rebuildGutters()
    {
        for (auto* gutter : gutters_) delete gutter; gutters_.clear();
        tracePhase("gutters");
        const auto* pair = currentPair(); if (!pair || editors_.size() < 2) return;
        const auto create = [this](ScintillaEditBase* Left, ScintillaEditBase* Right, int Side, int Position) {
            auto* gutter = new ChunkGutter(Left, Right, Side, panes_);
            panes_->insertWidget(Position, gutter); gutters_.push_back(gutter);
            gutter->choose_ = [this](auto Id, auto Revision, auto Choice) { chooseGutter(Id, Revision, Choice); };
        };
        if (merge_)
        {
            // Physical arrows point from each source toward the editable RESULT.
            panes_->insertWidget(1, output_->parentWidget());
            create(editors_[0], output_, 0, 1);
            create(output_, editors_[1], 1, 3);
        }
        else create(editors_[pair->inputs_[0]], editors_[pair->inputs_[1]], -1, panes_->indexOf(editors_[pair->inputs_[0]]->parentWidget()) + 1);
        updateGutters();
    }
    void CompareWindow::updateGutters()
    {
        const auto* pair = currentPair(); if (!pair || gutters_.isEmpty()) return;
        if (merge_)
        {
            for (auto* editor : editors_) { editor->send(SCI_MARKERDELETEALL, 11); editor->send(SCI_MARKERDELETEALL, 12); }
            const auto& model = merge_->Model();
            for (std::size_t i = 0; i < model.State().size(); ++i)
            {
                const auto& state = model.State()[i]; const auto& block = model.Plan().blocks_[i];
                if (!state.mapped_) continue;
                const bool resolved = state.resolution_ != Resolution::Unresolved;
                if (!resolved && (!model.Plan().hasBase_ || block.automatic_)) continue;
                const auto mark = [&](ScintillaEditBase* Editor, std::size_t Begin, std::size_t End) {
                    if (End <= Begin) return;
                    const auto first = Editor->send(SCI_LINEFROMPOSITION, Begin), last = Editor->send(SCI_LINEFROMPOSITION, End - 1);
                    for (auto line = first; line <= last; ++line) Editor->send(SCI_MARKERADD, line, resolved ? 12 : 11);
                };
                mark(editors_[0], block.leftBegin_, block.leftBegin_ + block.left_.size());
                mark(editors_[1], block.rightBegin_, block.rightBegin_ + block.right_.size()); mark(output_, state.begin_, state.end_);
            }
            for (auto* editor : editors_) ApplyCompareEditorColors(editor, dark_);
        }
        for (qsizetype side = 0; side < gutters_.size(); ++side)
        {
            auto* gutter = gutters_[side]; gutter->setEnabled(!busy()); std::vector<GutterChunk> chunks;
            if (merge_)
            {
                const auto& model = merge_->Model(); chunks.reserve(model.State().size());
                for (std::size_t i = 0; i < model.State().size(); ++i)
                {
                    const auto& state = model.State()[i]; const auto& block = model.Plan().blocks_[i];
                    // Unmapped edits cannot be drawn or applied at a trusted location.
                    if (!state.mapped_) continue;
                    const auto begin = side == 0 ? block.leftBegin_ : block.rightBegin_;
                    const auto end = begin + (side == 0 ? block.left_.size() : block.right_.size());
                    chunks.push_back({block.id_, side == 0 ? std::array{begin, state.begin_} : std::array{state.begin_, begin},
                        side == 0 ? std::array{end, state.end_} : std::array{state.end_, end}, true, state.resolution_ != Resolution::Unresolved, model.Plan().hasBase_ && !block.automatic_});
                }
                gutter->SetChunks(std::move(chunks), model.Revision());
            }
            else
            {
                const auto position = [this, pair](int Side, std::size_t Line) {
                    auto* editor = editors_[pair->inputs_[Side]];
                    const auto at = editor->send(SCI_POSITIONFROMLINE, Line);
                    return std::size_t(at < 0 ? editor->send(SCI_GETLENGTH) : at);
                };
                chunks.reserve(pair->changes_.size());
                for (const auto& change : pair->changes_)
                    chunks.push_back({chunks.size() + 1, {position(0, change.begin_), position(1, change.otherBegin_)},
                        {position(0, change.end_), position(1, change.otherEnd_)}});
                gutter->SetChunks(std::move(chunks), bufferGeneration_);
            }
        }
    }
    void CompareWindow::chooseGutter(std::uint64_t Id, std::uint64_t Revision, Resolution Choice)
    {
        if (busy()) return;
        if (merge_)
        {
            try
            {
                if (Choice == Resolution::Left || Choice == Resolution::Right)
                {
                    const auto verified = merge_->Model().Prepare(Id, Revision, Choice);
                    const auto& block = merge_->Model().Plan().blocks_[Id - 1];
                    const int side = Choice == Resolution::Left ? 0 : 1;
                    const auto begin = side ? block.rightBegin_ : block.leftBegin_;
                    const auto length = side ? block.right_.size() : block.left_.size();
                    if (applySelectedChunk(editors_[side], output_, begin, begin + length, verified.begin_, verified.end_, Id, Revision)) return;
                }
                merge_->Choose(Id, Revision, Choice);
                if (Id && Id <= std::uint64_t(changes_->topLevelItemCount())) changes_->setCurrentItem(changes_->topLevelItem(int(Id - 1)));
                selectBlock();
            }
            catch (const Failure& error) { state_->setText(hc::ui::ErrorText(error.code_)); }
            return;
        }
        try { applyInputChunk(Id, Revision, Choice); }
        catch (const Failure& error) { state_->setText(hc::ui::ErrorText(error.code_)); }
    }
    void CompareWindow::chooseBlock(Resolution Choice)
    {
        if (!merge_ || busy() || !changes_->currentItem()) return;
        const auto* item = changes_->currentItem();
        try
        {
            merge_->Choose(item->data(0, Qt::UserRole).toULongLong(), item->data(3, Qt::UserRole).toULongLong(), Choice);
            selectBlock();
        }
        catch (const Failure& error) { state_->setText(hc::ui::ErrorText(error.code_)); }
    }
    void CompareWindow::chooseSide(int Index)
    {
        if (!merge_ || busy() || result_.inputs_.size() <= Index) return;
        try { merge_->ChooseAll(Index == 0 ? Resolution::Left : Resolution::Right, result_.inputs_[Index].utf8_); }
        catch (const Failure& error) { state_->setText(hc::ui::ErrorText(error.code_)); }
    }
    void CompareWindow::updateMerge()
    {
        auto* Unresolved = findChild<QAction*>("nextUnresolved");
        Unresolved->setVisible(merge_ != nullptr);
        Unresolved->setEnabled(merge_ && !busy() && merge_->Model().UnresolvedCount());
        if (merge_) Unresolved->setText(tr("다음 미해결 (%1)").arg(merge_->Model().UnresolvedCount()));
        if (auto* Again = findChild<QAction*>("compareAgain")) Again->setEnabled(!busy() && !request_.file1_.isEmpty());
        if (!completed_) { openFiles_->setEnabled(!busy()); openFolders_->setEnabled(!busy()); }
        recoveryAction_->setEnabled(!busy());
        exportReport_->setEnabled(!busy() && !result_.largeText_ && result_.completion_ == "Complete" && (!sourceEditing_ || (!sourcePending_ && sourceValid_)));
        for (auto* action : encodingActions_)
        {
            const int role = action->data().toInt();
            const auto path = role == 0 ? request_.file1_ : role == 1 ? request_.file2_ : request_.base_.isEmpty() ? request_.file3_ : request_.base_;
            action->setEnabled(!busy() && !path.isEmpty() && (!result_.operation_.startsWith("directory") || request_.directory_.level_ == "text") && result_.extension_.isEmpty());
            const auto codec = InputEncoding(request_, role);
            action->setChecked(action->property("codec").toString() == (codec.isEmpty() ? "auto" : codec));
        }
        directory_->setEnabled(!busy() || directoryStreaming_);
        const bool directoryMode = !directory_->isHidden() || extensionView_ != nullptr;
        for (auto* action : wholeActions_) action->setVisible(!directoryMode);
        for (auto* action : blockActions_) action->setVisible(!directoryMode);
        save_->setVisible(!directoryMode);
        const bool searchable = !editors_.isEmpty() && !busy();
        const bool pairSelection = result_.operation_ == "compare3" && result_.completion_ == "Complete";
        pairSelectorAction_->setVisible(pairSelection); pairSelector_->setEnabled(pairSelection && !busy());
        find_->SetBusy(busy()); for (auto* action : findActions_) action->setEnabled(searchable);
        syncScroll_->setEnabled(scroll_ && !busy());
        alignRows_->setEnabled(scroll_ && !busy() && !multi_);
        alignAll_->setEnabled(currentPair() && editors_.size() >= 3 && !busy());
        showOverview_->setEnabled(scroll_ != nullptr || (extensionView_ && extensionView_->HasOverview()));
        if (extensionView_) extensionView_->SetOverviewVisible(showOverview_->isChecked());
        overview_->setVisible(scroll_ && showOverview_->isChecked());
        overview_->setEnabled(scroll_ && !busy() && (!sourceEditing_ || (!sourcePending_ && sourceValid_)));
        if (scroll_) scroll_->SetEnabled(syncScroll_->isChecked() && !busy() && !multi_ && currentPair());
        if (multi_) multi_->SetEnabled(syncScroll_->isChecked() && !busy());
        if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) {
            for (int i = 0; i < 3; ++i) findActions_[i]->setEnabled(!large->Busy());
            exportReport_->setEnabled(large->CanExport()); saveWork_->setEnabled(large->CanExport()); loadWork_->setEnabled(large->CanExport());
            recoverWork_->setEnabled(request_.mode_ == "merge" && large->CanExport()); reintegrate_->setEnabled(false); importDecisions_->setEnabled(false); exportDecisions_->setEnabled(false);
            save_->setVisible(true); save_->setText(request_.mode_ == "merge" ? tr("RESULT 저장") : tr("활성 문서 저장")); save_->setEnabled(large->CanSave());
            undo_->setEnabled(large->CanUndo(false)); redo_->setEnabled(large->CanUndo(true));
            for (auto* action : blockActions_) action->setEnabled(false); for (auto* action : wholeActions_) action->setEnabled(false); return;
        }
        if (auto* archive = dynamic_cast<ArchiveCompareView*>(extensionView_)) {
            saveWork_->setEnabled(false); loadWork_->setEnabled(false); recoverWork_->setEnabled(false); reintegrate_->setEnabled(false); importDecisions_->setEnabled(false); exportDecisions_->setEnabled(false); exportReport_->setEnabled(!archive->Busy());
            save_->setVisible(true); save_->setText(tr("활성 압축 저장")); save_->setEnabled(archive->CanSave()); undo_->setEnabled(archive->CanUndo(false)); redo_->setEnabled(archive->CanUndo(true)); return;
        }
        if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) {
            const bool Ready = !busy() && !Hex->Comparison()->pending_;
            cancel_->setEnabled(watcher_.isRunning() || Hex->Busy());
            for (int I = 0; I < 3; ++I) findActions_[I]->setEnabled(Ready);
            save_->setVisible(true); save_->setText(tr("활성 Hex 저장")); save_->setEnabled(Ready && Hex->CanSave());
            undo_->setEnabled(Ready && Hex->CanUndo(false)); redo_->setEnabled(Ready && Hex->CanUndo(true));
            saveWork_->setEnabled(false); loadWork_->setEnabled(false); recoverWork_->setEnabled(false); reintegrate_->setEnabled(false);
            importDecisions_->setEnabled(false); exportDecisions_->setEnabled(false); exportReport_->setEnabled(Ready); return;
        }
        const bool ready = merge_ && !busy();
        saveWork_->setEnabled(ready); loadWork_->setEnabled(ready); recoverWork_->setEnabled(ready); reintegrate_->setEnabled(ready);
        importDecisions_->setEnabled(ready && request_.takeAll_.isEmpty()); exportDecisions_->setEnabled(ready && request_.takeAll_.isEmpty());
        for (auto* action : blockActions_) action->setEnabled(false);
        for (auto* action : wholeActions_) action->setEnabled(ready);
        undo_->setEnabled(ready && output_->send(SCI_CANUNDO)); redo_->setEnabled(ready && output_->send(SCI_CANREDO));
        updateGutters();
        for (int i = 0; i < inputSaveActions_.size(); ++i) inputSaveActions_[i]->setVisible(sourceEditing_ && i < result_.inputs_.size() && !(i == 2 && !request_.base_.isEmpty()));
        if (sourceEditing_) { updateInputState(); return; }
        if (!merge_) return;
        const auto& model = merge_->Model();
        for (std::size_t i = 0; i < model.State().size(); ++i)
        {
            auto* item = changes_->topLevelItem(int(i)); const auto& block = model.State()[i];
            const auto label = block.resolution_ == Resolution::Unresolved ? tr("미해결") : block.resolution_ == Resolution::Left ? "LEFT" :
                block.resolution_ == Resolution::Right ? "RIGHT" : block.resolution_ == Resolution::Base ? "BASE" :
                block.resolution_ == Resolution::LeftThenRight ? "LEFT → RIGHT" : block.resolution_ == Resolution::RightThenLeft ? "RIGHT → LEFT" : block.resolution_ == Resolution::Omit ? tr("제거") : tr("수동 완료");
            item->setText(3, label + (block.mapped_ ? QString{} : tr(" · 위치 재검토")));
            item->setToolTip(3, block.mapped_ ? QString{} : tr("RESULT의 블록 위치를 확정할 수 없습니다. 전체 결과 검토 후 ‘전체 수동 완료’를 선택하거나 전체 방향을 다시 선택하십시오."));
            item->setData(3, Qt::UserRole, qulonglong(model.Revision()));
        }
        if (ready && changes_->currentItem())
        {
            const auto index = changes_->indexOfTopLevelItem(changes_->currentItem());
            const bool mapped = index >= 0 && model.State()[std::size_t(index)].mapped_;
            for (auto* action : blockActions_) action->setEnabled(mapped);
            baseChoice_->setEnabled(mapped && model.Plan().hasBase_);
        }
        save_->setEnabled(ready && model.UnresolvedCount() == 0 && !model.ReviewRequired());
        if (ready)
        {
            unresolved_ = model.UnresolvedCount() != 0 || model.ReviewRequired(); dirty_ = merge_->Dirty();
            exitCode_ = merge_->Saved() ? 0 : 3;
            state_->setText(tr("미해결: %1 / %2 — %3").arg(model.UnresolvedCount()).arg(model.State().size()).arg(merge_->Saved() ? tr("저장 완료") : tr("결과 저장 필요")));
            if (model.ReviewRequired()) state_->setText(tr("RESULT 보존 · 전체 재검토 필요 — 새 입력 확인 후 ‘전체 수동 완료’ 또는 전체 방향 선택 (미해결 %1)").arg(model.UnresolvedCount()));
            state_->setText(state_->text() + (unresolved_ ? tr(" · 저장 차단") : tr(" · 저장 가능")) + " · " + CompareDisplay(request_.output_));
            save_->setToolTip(state_->text());
        }
    }
    void CompareWindow::updateFormats()
    {
        for (qsizetype i = 0; i < formatLabels_.size(); ++i)
        {
            const bool output = i >= result_.inputs_.size();
            const auto source = output ? (request_.takeAll_ == "right" ? 1 : 0) : i;
            if (source >= result_.inputs_.size()) continue;
            const auto& input = result_.inputs_[source];
            formatLabels_[i]->setText(QString("%1 · %2%3%4").arg(input.encoding_, input.bom_ ? tr("BOM 있음") : tr("BOM 없음"),
                output ? tr(" · 저장 형식 (%1)").arg(source == 0 ? "LEFT" : "RIGHT") : QString{}, syntaxLabel(int(i))));
        }
    }
    QString CompareWindow::syntaxLabel(int Index) const
    {
        const auto language = Index < editors_.size() ? editors_[Index]->property("compareLanguage").toString() : QString{};
        if (language.isEmpty()) return {};
        const auto& Syntax = CompareLanguageById(language);
        return " · " + (Syntax.id_ == "none" ? tr("일반 텍스트") : Syntax.label_) + (request_.syntax_ == "auto" ? tr(" (자동)") : tr(" (지정)"));
    }
    void CompareWindow::selectBlock()
    {
        if (busy() || !changes_->currentItem() || !currentPair()) return;
        if (!merge_)
        {
            const auto* item = changes_->currentItem();
            if (multi_ && multi_->Ready()) { multi_->Reveal(editors_[currentPair()->inputs_[0]], item->data(1, Qt::UserRole).toULongLong()); return; }
            if (scroll_) scroll_->Reveal(item->data(1, Qt::UserRole).toULongLong(), item->data(2, Qt::UserRole).toULongLong());
            return;
        }
        const auto at = changes_->indexOfTopLevelItem(changes_->currentItem()); if (at < 0) return;
        const auto& block = merge_->Model().Plan().blocks_[std::size_t(at)];
        const auto& state = merge_->Model().State()[std::size_t(at)];
        if (scroll_) scroll_->Reveal(block.leftLine_, block.rightLine_);
        if (state.mapped_) { output_->send(SCI_SETSEL, state.begin_, sptr_t(state.end_)); output_->send(SCI_SCROLLCARET); }
        if (multi_ && multi_->Ready()) multi_->Reveal(state.mapped_ ? output_ : editors_[0],
            state.mapped_ ? std::size_t(output_->send(SCI_LINEFROMPOSITION, state.begin_)) : block.leftLine_);
    }
    void CompareWindow::navigateBlock(int Direction)
    {
        if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) { Hex->NavigateDifference(Direction); return; }
        if (directory_->isVisible() && (directoryStreaming_ || !busy())) { directory_->NavigateDifference(Direction); return; }
        if (busy()) return;
        if (const int Count = virtualChanges_->model()->rowCount()) {
            const int At = virtualChanges_->currentIndex().row();
            const int Target = At < 0 ? (Direction > 0 ? 0 : Count - 1) : (At + Direction + Count) % Count;
            if (At == Target) selectVirtualChange(Target);
            else virtualChanges_->setCurrentIndex(virtualChanges_->model()->index(Target, 0));
            return;
        }
        const auto count = changes_->topLevelItemCount(); if (!count) return;
        const auto at = changes_->indexOfTopLevelItem(changes_->currentItem());
        auto* target = changes_->topLevelItem(at < 0 ? (Direction > 0 ? 0 : count - 1) : (at + Direction + count) % count);
        if (target == changes_->currentItem()) selectBlock(); else changes_->setCurrentItem(target);
    }
    void CompareWindow::save()
    {
        if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) { Hex->SaveActive(); return; }
        if (auto* archive = dynamic_cast<ArchiveCompareView*>(extensionView_)) { archive->SaveActive(); return; }
        if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) { large->SaveActive(); return; }
        if (sourceEditing_) { saveInput(activeInput_); return; }
        if (!output_ || busy()) return;
        if (unresolved_) { hc::ui::MessageDialog::information(this, tr("충돌 해결"), tr("충돌을 검토하고 ‘수동 해결 완료’를 선택하십시오.")); return; }
        const auto text = contents(output_);
        output_->send(SCI_SETREADONLY, 1); save_->setEnabled(false); saving_ = true; state_->setText(tr("저장 중…"));
        awaitingResult_ = true;
        watcher_.setFuture(QtConcurrent::run([request = request_, result = result_, text]() mutable {
            try { SaveResult(request, result, text); }
            catch (const std::exception& error) { result.exitCode_ = 2; result.error_ = QString::fromUtf8(error.what()); }
            return result;
        }));
        updateMerge();
    }
    void CompareWindow::SaveWork(const QString& Path, bool ReplaceExisting) { if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) { large->SaveWork(Path, ReplaceExisting); return; } transferWork(Path, false, ReplaceExisting); }
    void CompareWindow::LoadWork(const QString& Path) { if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) { large->LoadWork(Path); return; } transferWork(Path, true, false); }
    void CompareWindow::RecoverWork(const QString& Path) { if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) { large->RecoverWork(Path); return; } transferWork(Path, true, false, false, true); }
    void CompareWindow::ImportDecisions(const QString& Path) { transferWork(Path, true, false, true); }
    void CompareWindow::ExportDecisions(const QString& Path, bool ReplaceExisting) { transferWork(Path, false, ReplaceExisting, true); }
    void CompareWindow::transferWork(const QString& Path, bool Loading, bool ReplaceExisting, bool Decisions, bool RecoverText)
    {
        if (!merge_ || busy() || Path.isEmpty()) return;
        const auto absolute = ComparePath(Path);
        const auto expected = absolute.compare(workPath_, Qt::CaseInsensitive) == 0 ? workExpected_ : std::nullopt;
        const MergeWork work = Loading ? MergeWork{} : MergeWork{contents(output_), merge_->Model().State(), merge_->Model().ReviewRequired()};
        canceled_ = std::make_shared<std::atomic_bool>(false);
        output_->send(SCI_SETREADONLY, 1); cancel_->setEnabled(true);
        auto input = request_; if (Decisions && !workPath_.isEmpty()) input.protectedInputs_.append(workPath_);
        workWatcher_.setFuture(QtConcurrent::run([path = absolute, input, session = result_, work, expected, Loading, ReplaceExisting, Decisions, RecoverText, cancel = canceled_] {
            WorkTransfer transfer; transfer.path_ = path; transfer.loading_ = Loading; transfer.decisions_ = Decisions;
            Budget limits; limits.canceled_ = cancel.get(); limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(input.timeoutMs_);
            try
            {
                if (Decisions) transfer.file_ = Loading ? LoadDecisionWorkFile(path, input, session, limits) : SaveDecisionWorkFile(path, input, session, work, ReplaceExisting, limits);
                else transfer.file_ = Loading ? LoadMergeWorkFile(path, input, session, limits, RecoverText) : SaveMergeWorkFile(path, input, session, work, expected, ReplaceExisting, limits);
            }
            catch (const SaveRecoveryFailure& error) { transfer.error_ = QString::fromUtf8(error.what()); transfer.file_.recovery_ = error.recovery_; }
            catch (const std::exception& error) { transfer.error_ = QString::fromUtf8(error.what()); }
            return transfer;
        }));
        updateMerge(); state_->setText(Decisions ? (Loading ? tr("결정 계획 불러오는 중…") : tr("결정 계획 내보내는 중…")) : (Loading ? tr("작업 불러오는 중…") : tr("작업 저장 중…")));
    }
    void CompareWindow::ExportReport(const QString& Path, bool ReplaceExisting)
    {
        if (auto* Hex = dynamic_cast<HexCompareView*>(extensionView_)) { Hex->ExportReport(Path); return; }
        if (auto* archive = dynamic_cast<ArchiveCompareView*>(extensionView_)) { archive->ExportReport(Path, ReplaceExisting); return; }
        if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) { large->ExportReport(Path, ReplaceExisting); return; }
        if (Path.isEmpty() || !exportReport_->isEnabled() || busy() || (sourceEditing_ && (sourcePending_ || !sourceValid_))) return;
        auto session = result_; QJsonArray workingInputs;
        for (int i = 0; i < session.inputs_.size(); ++i)
        {
            const auto& text = session.inputs_[i].utf8_;
            workingInputs.append(QJsonObject{{"index", i + 1}, {"utf8Sha256", QString::fromLatin1(hc::crypto::Sha256::Hash(text).toHex())},
                {"modified", sourceEditing_ && i < editors_.size() && bool(editors_[i]->send(SCI_GETMODIFY))}});
        }
        QJsonObject view{{"capturedUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"scope", sourceEditing_ ? "working-buffers" : "loaded-snapshots"}, {"workingInputs", workingInputs}, {"guiExitCode", exitCode_}};
        if (!session.extension_.isEmpty()) view.remove("workingInputs");
        if (merge_)
        {
            auto plan = std::make_shared<MergePlan>(*session.plan_); plan->initial_ = merge_->Model().State(); session.plan_ = plan;
            const auto text = contents(output_);
            view["workingResult"] = QJsonObject{{"utf8Sha256", QString::fromLatin1(hc::crypto::Sha256::Hash(text).toHex())},
                {"bytes", text.size()}, {"modified", merge_->Dirty()}, {"saved", merge_->Saved()}, {"reviewRequired", merge_->Model().ReviewRequired()}};
        }
        auto input = request_; if (!workPath_.isEmpty()) input.protectedInputs_.append(workPath_);
        canceled_ = std::make_shared<std::atomic_bool>(false);
        reportWatcher_.setFuture(QtConcurrent::run([path = ComparePath(Path), input, session, view, ReplaceExisting, cancel = canceled_] {
            ReportTransfer transfer; transfer.path_ = path;
            Budget limits; limits.canceled_ = cancel.get(); limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(input.timeoutMs_);
            try { transfer.file_ = SaveComparisonReport(path, input, session, view, ReplaceExisting, limits); }
            catch (const SaveRecoveryFailure& error) { transfer.error_ = QString::fromUtf8(error.what()); transfer.file_.recovery_ = error.recovery_; }
            catch (const std::exception& error) { transfer.error_ = QString::fromUtf8(error.what()); }
            return transfer;
        }));
        updateMerge(); cancel_->setEnabled(true); state_->setText(tr("비교 보고서 저장 중…"));
    }
    void CompareWindow::applyInlineHighlights()
    {
        const auto* pair = currentPair();
        tracePhase("inline");
        const bool enabled = inlineHighlights_->isChecked() && pair;
        inlineHighlights_->setEnabled(pair != nullptr);
        const auto* detail = pair ? &pair->inline_ : nullptr;
        if (multi_ && pair) detail = multi_->Inline(editors_[pair->inputs_[0]], editors_[pair->inputs_[1]]);
        const auto* resultDetail = multi_ && !request_.base_.isEmpty() && output_ && editors_.size() == 4 ? multi_->Inline(editors_[2], output_) : nullptr;
        const auto skipped = (detail ? detail->skippedLines_ : 0) + (resultDetail ? resultDetail->skippedLines_ : 0);
        inlineStatus_->setVisible(enabled && skipped != 0);
        inlineStatus_->setText(tr("문자 강조 일부 생략 (%1줄)").arg(skipped));
        inlineHighlights_->setToolTip(resultDetail ? tr("원본 비교 쌍과 BASE ↔ RESULT의 문자 차이를 공통 정렬 기준으로 표시합니다.") : tr("선택한 비교 쌍의 문자 차이를 표시합니다."));
        for (qsizetype index = 0; index < editors_.size(); ++index)
        {
            auto* editor = editors_[index];
            const auto current = editor->send(SCI_GETINDICATORCURRENT), value = editor->send(SCI_GETINDICATORVALUE);
            editor->send(SCI_SETINDICATORCURRENT, sourceDifferenceIndicator);
            editor->send(SCI_INDICATORCLEARRANGE, 0, editor->send(SCI_GETLENGTH));
            editor->send(SCI_INDICSETSTYLE, sourceDifferenceIndicator, INDIC_ROUNDBOX);
            editor->send(SCI_INDICSETFORE, sourceDifferenceIndicator, color(CompareColor("inline", dark_)));
            editor->send(SCI_INDICSETALPHA, sourceDifferenceIndicator, CompareAlpha("inlineAlpha", dark_));
            editor->send(SCI_INDICSETOUTLINEALPHA, sourceDifferenceIndicator, 160);
            editor->send(SCI_INDICSETUNDER, sourceDifferenceIndicator, 1);
            editor->send(SCI_SETINDICATORVALUE, 1);
            int side = pair && index == pair->inputs_[0] ? 0 : pair && index == pair->inputs_[1] ? 1 : -1;
            const auto* decoration = detail;
            if (resultDetail && (index == 2 || editor == output_)) { decoration = resultDetail; side = index == 2 ? 0 : 1; }
            if (enabled && decoration && side >= 0)
                for (const auto& range : decoration->ranges_[std::size_t(side)])
                    editor->send(SCI_INDICATORFILLRANGE, uptr_t(range.begin_), sptr_t(range.end_ - range.begin_));
            editor->send(SCI_SETINDICATORCURRENT, uptr_t(current)); editor->send(SCI_SETINDICATORVALUE, uptr_t(value));
        }
    }
    void CompareWindow::applyAppearance(bool SelectTheme)
    {
        auto& theme = fm::style::ThemeManager::instance();
        if (SelectTheme) theme.setScheme(themeScheme(themeMode_));
        dark_ = theme.colors().isDark();
        for (auto* action : findChildren<QAction*>()) if (action->property("compareIcon").isValid())
            action->setIcon(style()->standardIcon(QStyle::StandardPixmap(action->property("compareIcon").toInt())));
        if (qApp->font() != uiFont_) qApp->setFont(uiFont_);
        virtualChanges_->setFont(listFont_); changes_->setFont(listFont_); find_->SetListFont(listFont_); directory_->SetListFont(listFont_); semantic_->SetListFont(listFont_);
        if (extensionView_) { if (auto* large = dynamic_cast<LargeTextView*>(extensionView_)) large->SetDark(dark_); extensionView_->SetListFont(listFont_); extensionView_->SetTextFont(textFont_); }
        // Surface, text, caret, gutter, selections and the changed-line marker follow the product tokens; the
        // syntax hues stay per light/dark so comments, keywords and strings keep their meaning.
        const auto& tokens = theme.colors();
        const QColor background = tokens[fm::style::Token::Surface], foreground = tokens[fm::style::Token::Fg];
        const auto family = textFont_.family().toUtf8();
        for (auto* editor : editors_)
        {
            editor->send(SCI_STYLESETFORE, STYLE_DEFAULT, color(foreground)); editor->send(SCI_STYLESETBACK, STYLE_DEFAULT, color(background));
            editor->send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<sptr_t>(family.constData()));
            editor->send(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, sptr_t(textFont_.pointSizeF() * 100)); editor->send(SCI_STYLECLEARALL);
            ApplyCompareSyntaxColors(editor, editor->property("compareLexerId").toInt(), dark_);
            editor->send(SCI_STYLESETBACK, STYLE_LINENUMBER, color(tokens[fm::style::Token::Alt]));
            editor->send(SCI_SETCARETFORE, color(foreground));
            // Search keeps focus in the find bar. Both active and inactive
            // selections must remain readable against Light/Dark syntax colors.
            for (const auto element : {SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_ADDITIONAL_TEXT,
                SC_ELEMENT_SELECTION_INACTIVE_TEXT, SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_TEXT})
                editor->send(SCI_SETELEMENTCOLOUR, element, color(foreground) | 0xff000000u);
            for (const auto element : {SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_ADDITIONAL_BACK})
                editor->send(SCI_SETELEMENTCOLOUR, element, color(tokens[fm::style::Token::AccentSoft]) | 0xff000000u);
            for (const auto element : {SC_ELEMENT_SELECTION_INACTIVE_BACK, SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_BACK})
                editor->send(SCI_SETELEMENTCOLOUR, element, color(tokens[fm::style::Token::SelIn]) | 0xff000000u);
            editor->send(SCI_MARKERSETBACK, 8, color(tokens[fm::style::Token::WarnBg]));
            ApplyCompareEditorColors(editor, dark_);
        }
        // 종이색 창 띠(Carbon 시안 cp-* · SPEC 4): 창 도구 모음 줄 md 40(단추 32 가운데) · 상태 표시줄 24.
        // 상태 표시줄은 명시 최소 높이(0 이면 명시가 풀려 예전처럼 내용 높이 22)로 둔다.
        const bool paper = tokens.isPaperFluent();
        for (const auto* name : {"comparisonToolbar", "mergeToolbar"})
            if (auto* bar = findChild<QToolBar*>(name)) bar->setContentsMargins(0, paper ? 4 : 0, 0, paper ? 4 : 0);
        statusBar()->setMinimumHeight(paper ? 24 : 0);
        applyInlineHighlights(); applyFunctionMarks(); overview_->SetDark(dark_); tracePhase("appearance");
        ApplyCompareShortcuts(this); find_->RefreshAppearance();
        for (auto* gutter : gutters_) gutter->update();
        if (extensionView_) { extensionView_->update(); for (auto* child : extensionView_->findChildren<QWidget*>()) child->update(); }
    }
    void CompareWindow::saveAppearance()
    {
        auto settings = ActiveCompareSettings(); settings.theme_ = themeMode_; settings.fonts_ = {uiFont_, listFont_, textFont_};
        const QList<QAction*> actions{alignAll_, alignRows_, syncScroll_, inlineHighlights_, showOverview_};
        for (int i = 0; i < 5; ++i) settings.view_[i] = actions[i]->isChecked();
        QString error; if (settings.Save(error)) SetActiveCompareSettings(settings); else state_->setText(error);
    }
    void CompareWindow::syncThemeActions()
    {
        for (const auto& [name, mode] : {std::pair{"productTheme", "product"}, std::pair{"darkTheme", "dark"}})
            if (auto* action = findChild<QAction*>(name)) { const QSignalBlocker block(action); action->setChecked(themeMode_ == mode); }
    }
    void CompareWindow::showSettings()
    {
        static QPointer<CompareSettingsDialog> open;
        if (open) { open->raise(); open->activateWindow(); return; }
        auto settings = ActiveCompareSettings(); settings.theme_ = themeMode_; settings.fonts_ = {uiFont_, listFont_, textFont_};
        const QList<QAction*> actions{alignAll_, alignRows_, syncScroll_, inlineHighlights_, showOverview_};
        for (int i = 0; i < 5; ++i) settings.view_[i] = actions[i]->isChecked();
        CompareSettingsDialog dialog(settings, this); open = &dialog;
        dialog.applied_ = [](const CompareSettings& Settings) {
            for (auto* widget : QApplication::topLevelWidgets()) if (auto* window = dynamic_cast<CompareWindow*>(widget))
            {
                window->themeMode_ = Settings.theme_; window->uiFont_ = Settings.fonts_[0]; window->listFont_ = Settings.fonts_[1]; window->textFont_ = Settings.fonts_[2];
                const QList<QAction*> targets{window->alignAll_, window->alignRows_, window->syncScroll_, window->inlineHighlights_, window->showOverview_};
                for (int i = 0; i < 5; ++i) targets[i]->setChecked(Settings.view_[i]);
                window->syncThemeActions(); window->applyAppearance();
            }
        };
        dialog.exec();
    }
    void CompareWindow::chooseFont(const QString& Role)
    {
        auto& font = Role == "ui" ? uiFont_ : Role == "list" ? listFont_ : textFont_; bool ok = false;
        const auto selected = QFontDialog::getFont(&ok, font, this, Role.toUpper()); if (ok) { font = selected; applyAppearance(); saveAppearance(); }
    }
    void CompareWindow::BindRequest(std::function<void(int)> Completed)
    {
        completed_ = std::move(Completed); openFiles_->setEnabled(false); openFolders_->setEnabled(false);
        if (RemotePath(request_.file1_) || RemotePath(request_.file2_)) {
            const auto Mode = result_.operation_.startsWith("directory") || request_.mode_ == "directory" ? tr("폴더 비교") : tr("파일 비교");
            setWindowTitle(tr("%1 ↔ %2 — %3 — HyperCompare").arg(CompareDisplay(request_.file1_), CompareDisplay(request_.file2_), Mode));
        } else setWindowTitle("HyperCompare — " + QFileInfo(request_.file1_).fileName() + " ↔ " + QFileInfo(request_.file2_).fileName());
    }
    bool CompareWindow::busy() const { return opening_ || awaitingResult_ || finishing_ || (extensionView_ && extensionView_->Busy()) || (directory_ && directory_->Busy()) || watcher_.isRunning() || workWatcher_.isRunning() || reportWatcher_.isRunning() || inputSaveWatcher_.isRunning() || (directoryMerge_ && directoryMerge_->Busy()) || (recoveryDialog_ && recoveryDialog_->Busy()); }
    void CompareWindow::CancelRemoteRequest() { if (opening_) CompareClient()->Cancel(opening_); canceled_->store(true); if (request_.directoryProgress_) request_.directoryProgress_->Wake(); tracePhase("cancel"); if (extensionView_) extensionView_->Cancel(); if (directory_) directory_->Cancel(); if (directoryMerge_) directoryMerge_->Cancel(); if (recoveryDialog_) recoveryDialog_->Cancel(); }
    void CompareWindow::closeEvent(QCloseEvent* Event)
    {
        if (busy()) { CancelRemoteRequest(); closing_ = true; Event->ignore(); return; }
        if (dirty_ && hc::ui::MessageDialog::question(this, tr("수정 결과"), tr("저장하지 않은 결과를 버리고 닫으시겠습니까?")) != QMessageBox::Yes) { closing_ = false; Event->ignore(); return; }
        Event->accept(); if (auto completed = std::move(completed_)) completed(exitCode_);
    }
}
