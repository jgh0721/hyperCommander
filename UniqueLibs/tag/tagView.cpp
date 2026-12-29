#include "stdafx.h"
#include "tagView.hpp"
#include "HyperCommander/UIs/registryDraftNotice.hpp"
#include <QJsonDocument>
#include <QScrollBar>
#include "UniqueLibs/qtDialogOutline.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "tagTransformDialog.hpp"
#include "tagCommands.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "HyperCommander/UIs/cmpPanel.hpp"
#include <QDesktopServices>
#include <QClipboard>
#include "HyperCommander/UIs/Components/fileRowSelection.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/meta/tagSettings.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <QtitanGrid.h>
#include "UniqueLibs/qtitanColumnAlignment.hpp"
#include "UniqueLibs/fileIconService.hpp"
#include <fmwidgets/StarRating.h>
#include <QStyledItemDelegate>
#include <QInputDialog>
#include <fmstyle/StyleProps.h>
#include <fmstyle/StylePaint.h>
#include "tagFont.hpp"
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include <fmwidgets/DialogWidgets.h>
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/Menu.h>
#include <QtConcurrent/QtConcurrentRun>
#include <QCryptographicHash>
#include <QSaveFile>
#include "commonLibs/meta/journalStore.hpp"

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagView, "hc.tag.tagView")

namespace hc::tag
{
    namespace {
        QJsonObject settingsObject()
        {
            return settings::AppSettings().Read(settings::Section::General).toObject()["tags"].toObject();
        }

        class RatingDelegate final : public QStyledItemDelegate {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint(QPainter* Painter,const QStyleOptionViewItem& Option,const QModelIndex& Index) const override
            {
                const auto Source=Index.data(Qtitan::QueryIndexRole).value<QModelIndex>();
                const auto Cell=Source.isValid() ? Source : Index;
                if (!Cell.data().isValid()) return;
                bool Valid=false;
                const auto Value=Cell.data().toInt(&Valid);
                auto Palette=Option.palette;
                const auto Pending=Cell.data(Qt::ForegroundRole).value<QColor>();
                if (Pending.isValid()) {
                    Palette.setColor(QPalette::Highlight,Pending);
                    Palette.setColor(QPalette::Text,Pending);
                }
                fm::ui::StarRating::Paint(Painter,Option.rect.adjusted(4,2,-4,-2),Valid ? Value : -1,Palette);
            }
        };

        class KindFilter final : public QSortFilterProxyModel {
        public:
            using QSortFilterProxyModel::QSortFilterProxyModel;
            void Search(const QString& Text) { beginFilterChange(); text_=Text.trimmed(); endFilterChange(Direction::Rows); }
            QVariant data(const QModelIndex& Index,int Role) const override
            {
                if (Index.isValid() && Index.column()==0 && Role==Qt::DecorationRole) {
                    const auto& Item=static_cast<TagGridModel*>(sourceModel())->Row(mapToSource(Index).row());
                    auto& Service=icons::FileIconService::Instance();
                    auto* Owner=const_cast<KindFilter*>(this);
                    if (Item.Directory()) return Service.DefaultIcon(true,32,true,Owner);
                    icons::Request Request;
                    Request.kind_=icons::Kind::Associated;
                    Request.extension_=Item.extension_;
                    auto Image=Service.Read(Request,Owner).pixmap_;
                    return Image.isNull() ? Service.DefaultIcon(false,32,true,Owner) : Image;
                }
                return QSortFilterProxyModel::data(Index,Role);
            }
            void Set(Kind K) { beginFilterChange(); kind_=K; endFilterChange(Direction::Rows); }
        protected:
            bool filterAcceptsRow(int Row,const QModelIndex&) const override
            {
                const auto& Item=static_cast<TagGridModel*>(sourceModel())->Row(Row);
                if (Item.kind_==Kind::Parent) return true;
                if (!Item.Directory() && kind_!=Kind::All && Item.kind_!=kind_) return false;
                if (text_.isEmpty() || Item.name_.contains(text_,Qt::CaseInsensitive)) return true;
                if (!Item.Media()) return false;
                for (int I=1;I<sourceModel()->columnCount();++I)
                    if (sourceModel()->index(Row,I).data(Qt::EditRole).toString().contains(text_,Qt::CaseInsensitive)) return true;
                return false;
            }
        private:
            QString text_;
            Kind kind_=Kind::All;
        };

        struct Pictures {
            int row_;
            meta::FileKey key_;
            std::optional<Values> refs_;
            QHash<QByteArray,QByteArray> data_;
        };

        void explain(QWidget* Parent,const QString& Code)
        {
            const auto Error=ui::DescribeError(Code);
            hc::ui::MessageDialog::warning(Parent,QObject::tr("태그 저장"),Error.description_+" "+Error.recovery_+"\n"+Code);
        }
    }

    bool TagView::Enabled() { return meta::TagsEnabled(settingsObject()); }

    TagView::TagView(const QStringList& Paths,const QStringList& Selected,QWidget* Parent,bool Quick,QList<TagRow> Rows)
        : CViewT(Parent),model_(new TagGridModel(this)),proxy_(new KindFilter(this)),quick_(Quick)
    {
        setObjectName("tagView");
        qApp->setProperty("hc.tag.separator",settingsObject()["edit"].toObject()["separator"].toInt());
        auto* Shortcut=new QShortcut(QKeySequence::fromString(hc::defaults::edit::Shortcut("file.save"),QKeySequence::PortableText),this);
        Shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(Shortcut,&QShortcut::activated,this,[this]{if (quick_) emit form_->save(); else Save();});
        viewMode_=VM_SYSTEM;
        auto* Root=new QVBoxLayout(this);
        Root->setContentsMargins(0,0,0,0);
        Root->setSpacing(0);
        model_->Load(Paths,meta::Service::Shared(settings::Paths().directory_,settingsObject()),std::move(Rows));
        proxy_->setSourceModel(model_);
        auto* Splitter=new QSplitter(Qt::Vertical);
        Splitter->setChildrenCollapsible(false);
        Splitter->setHandleWidth(4);
        if (!quick_) {
            toolbar();
            Root->addWidget(strip_);
            grid_=new Qtitan::Grid(Splitter);
            grid_->setObjectName("tagGrid");
            grid_->setViewType(Qtitan::Grid::TableView);
            view_=grid_->view<Qtitan::GridTableView>();
            auto& Opt=view_->options();
            Opt.setAutoCreateColumns(false);
            Opt.setGroupsHeader(false);
            Opt.setModelDecoration(true);
            Opt.setSelectedDecorationOpacity(1.0);
            Opt.setFocusFollowsMouse(false);
            Opt.setGridLines(Qtitan::LinesNone);
            Opt.setDragEnabled(false);
            Opt.setDropEnabled(false);
            view_->setModel(proxy_);
            view_->tableOptions().setColumnsQuickCustomization(false);
            view_->tableOptions().setColumnsQuickMenuVisible(false);
            view_->tableOptions().setColumnAutoWidth(false);
            view_->setFileManagerMode(true);
            Opt.setRubberBandSelection(false);
            view_->tableOptions().setRowsQuickSelection(false);
            useFileRowFocus(view_,TagGridModel::UnsupportedRole);
            icons::FileIconService::Instance().Subscribe(proxy_,[this]{
                if (!closing_ && proxy_->rowCount()) emit proxy_->dataChanged(proxy_->index(0,0),proxy_->index(proxy_->rowCount()-1,0),{Qt::DecorationRole});
            });
            widths_.setSingleShot(true);
            connect(&widths_,&QTimer::timeout,this,&TagView::fitColumns);
            connect(model_,&QAbstractItemModel::dataChanged,this,[this](const QModelIndex& Start) {
                if (Start.row()<64 && !widths_.isActive()) widths_.start(120);
            });
            for (int I=0;I<model_->columnCount();++I) addColumn(I);
            connect(view_,&Qtitan::GridViewBase::contextMenu,this,[this](Qtitan::ContextMenuEventArgs* Args) {
                Args->setHandled(true);
                const auto Hit=Args->hitInfo();
                using HitInfo=Qtitan::GridHitInfo;
                const auto Point=std::exchange(menuPoint_,QPoint{});
                const auto Global=Point.isNull() ? QCursor::pos() : Point;
                const bool Shell=std::exchange(shellMenu_,false);
                if (Hit.info()==HitInfo::Column || Hit.info()==HitInfo::GroupRow || Hit.info()==HitInfo::GroupBranchButton) {
                    auto* C=Hit.info()==HitInfo::Column ? view_->getColumn(Hit.columnIndex()) :
                        view_->groupColumnCount() ? view_->groupColumnByIndex(0) : nullptr;
                    if (C) headerMenu(Global,view_->getDataBinding(C)->column());
                    return;
                }
                const bool Cell=Hit.info()==HitInfo::Cell && Hit.row().isValid();
                if (Cell) {
                    if (!view_->modelController()->isRowSelected(Hit.row())) view_->deselectAll();
                    view_->setFocusedRowIndex(Hit.row().rowIndex(),Qt::ControlModifier);
                    view_->setFocusedColumnIndex(Hit.columnIndex(),Qt::ControlModifier);
                }
                selection();
                if (Cell && Shell) fileAction("shell",Global);
                else rowMenu(Global,!Cell);
            });
            for (auto* Action : view_->actions()) { Action->disconnect(); Action->setShortcut({}); }
            connect(view_,&Qtitan::GridViewBase::sortingChanged,this,[this] {
                for (int I=0;I<model_->columnCount();++I) {
                    auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
                    if (C && C->sortOrder()!=Qtitan::SortNone) {
                        model_->Order(I,C->sortOrder()==Qtitan::SortDescending);
                        return;
                    }
                }
                model_->Order(-1,false);
            },Qt::QueuedConnection);
            // Qtitan resets a hidden focused column to the first column before
            // columnVisibleChanged. Remember its location for the nearest neighbour.
            connect(view_,&Qtitan::GridViewBase::focusColumnChanged,this,[this](int Old,int) {
                const auto* Previous=view_->getColumn(Old);
                if (Previous && !Previous->isVisible()) hiddenFocus_=Previous->visualIndex();
            });
            connect(view_,&Qtitan::GridViewBase::columnVisibleChanged,this,[this](Qtitan::GridColumnBase*,bool Visible) {
                if (!Visible && hiddenFocus_>=0) focusColumn({},std::exchange(hiddenFocus_,-1));
                grid_->viewport()->update();
            });
            connect(view_,&Qtitan::GridViewBase::columnMoved,this,[this]{grid_->viewport()->update();});
            grid_->viewport()->setFocusPolicy(Qt::StrongFocus);
            grid_->installEventFilter(this);
            grid_->viewport()->installEventFilter(this);
            selectionTimer_.setSingleShot(true);
            connect(&selectionTimer_,&QTimer::timeout,this,&TagView::selection);
            const auto Update=[this]{selectionTimer_.start(0);};
            connect(view_,&Qtitan::GridViewBase::selectionChanged,this,Update);
            connect(view_,&Qtitan::GridViewBase::focusRowChanged,this,Update);
        }
        form_=new TagForm(model_,quick_,Splitter);
        BindForm(form_);
        recovery_=new hc::ui::DraftNotice(this);
        Root->addWidget(recovery_);
        Root->addWidget(Splitter,1);
        if (!quick_) {
            Splitter->setStretchFactor(0,1);
            Splitter->setSizes({390,205}); // Reserve space for the second line of the artwork caption.
        }
        connect(model_,&TagGridModel::changed,this,&TagView::updateButtons);
        connect(model_,&TagGridModel::loaded,this,[this](int I) {
            if (pending_) { checkDraft(); return; }
            if (selected_.contains(I)) {
                refresh();
                if (!waitingField_.isEmpty()) FocusEditor(QString(waitingField_));
            }
        });
        connect(qApp,&QApplication::focusChanged,this,[this](QWidget*,QWidget* Now) {
            if (active_ && !active_->CurrentField().isEmpty()) lastField_=active_->CurrentField();
            if (Now && isAncestorOf(Now)) emit sig_NotifyViewActivated();
            if (!closing_) emit summaryChanged();
        });
        Select(quick_ ? Paths : Selected);
        updateButtons();
    }

    TagView::~TagView()
    {
        CloseView();
        if (view_) {
            icons::FileIconService::Instance().Unsubscribe(proxy_);
            view_->setModel(nullptr);
        }
    }

    void TagView::CloseView()
    {
        if (closing_) return;
        closing_=true;
        emit closed();
        ++generation_;
        artStop_.request_stop();
        selectionTimer_.stop();
    }

    void TagView::toolbar()
    {
        using namespace fm::ui;
        strip_=new QWidget;
        strip_->setObjectName("tagToolbar");
        auto* Bar=new QHBoxLayout(strip_);
        Bar->setContentsMargins(8,4,8,4);
        Bar->setSpacing(ToolGap);
        auto Add=[&](const QString& Text,auto Action) {
            auto* B=new Button(Text);
            B->setCompact(true);
            BindScreenFont(B,12);
            buttons_.append(B);
            Bar->addWidget(B);
            connect(B,&Button::clicked,this,Action);
        };
        Add(tr("저장"),[this]{Save();});
        Add(tr("되돌리기"),&TagView::Revert);
        // 이름과 태그를 서로 옮기는 일은 '⋯' 메뉴와 목록의 오른쪽 클릭 메뉴에서 한다.
        Add(tr("파일 이름 → 태그"),[this]{emit transformRequested(0);});
        Add(tr("태그 → 이름"),[this]{emit transformRequested(1);});
        Add(tr("자동 번호"),[this]{emit transformRequested(2);});
        for (int I=2;I<=4;++I) buttons_[I]->hide();
        Add(tr("매칭"),[this] {
            if (!detail_) emit detailRequested(true);
            emit lookupRequested(VideoLookup());
        });
        buttons_.last()->setObjectName("tagLookupAction");
        connect(this,&TagView::transformRequested,this,[this](int Action) {
            if (active_ && active_->Valid() && !saving_) TagTransformDialog::Run(this,Action);
        });
        auto* Line=new QFrame;
        Line->setFrameShape(QFrame::VLine);
        Line->setFixedHeight(16);
        Bar->addWidget(Line);
        kinds_=new QButtonGroup(this);
        const glyph::Glyph Icons[]={glyph::None,glyph::Audio,glyph::Image,glyph::Video,glyph::None};
        for (int K=0;K<=4;++K) {
            auto* B=new Button(QString{});
            B->setCompact(true);
            B->setGlyph(Icons[K]);
            BindScreenFont(B,12);
            B->setCheckable(true);
            kinds_->addButton(B,K);
            buttons_.append(B);
            Bar->addWidget(B);
        }
        connect(kinds_,&QButtonGroup::idClicked,this,&TagView::filter);
        updateKinds();
        search_=new QLineEdit;
        search_->setObjectName("tagFilter");
        search_->setClearButtonEnabled(true);
        search_->setPlaceholderText(tr("필터"));
        // 쓰지 않을 때는 옆의 단추만 한 크기로 두고, 누르거나 글이 있으면 넓힌다.
        BindScreenFont(search_,12,QFont::Normal,24);
        search_->installEventFilter(this);
        fitSearch();
        connect(search_,&QLineEdit::textChanged,this,[this](const QString& Text) {
            fitSearch();
            static_cast<KindFilter*>(proxy_)->Search(Text);
            Select({});
        });
        Bar->addWidget(search_);
        Bar->addStretch();
        overflow_=new QToolButton;
        overflow_->setObjectName("tagMore");
        overflow_->setIcon(fm::style::glyphIcon(fm::style::Glyph::More,palette().color(QPalette::Text),16));
        BindScreenFont(overflow_,12,QFont::Normal,24);
        overflow_->setPopupMode(QToolButton::InstantPopup);
        auto* Menu=new fm::ui::Menu(overflow_);
        overflow_->setMenu(Menu);
        connect(Menu,&QMenu::aboutToShow,this,[this,Menu] {
            Menu->clear();
            for (auto* B : buttons_) if (B->isHidden() && !B->text().isEmpty()) {
                auto* A=Menu->addAction(B->text(),B,&QAbstractButton::click);
                A->setEnabled(B->isEnabled());
                A->setCheckable(B->isCheckable());
                A->setChecked(B->isChecked());
            }
            if (search_->isHidden()) Menu->addAction(tr("필터…"),this,[this]{
                bool Ok=false;
                const auto Text=QInputDialog::getText(this,tr("태그 필터"),tr("파일 이름 또는 태그"),QLineEdit::Normal,search_->text(),&Ok);
                if (Ok) search_->setText(Text);
            });
            const auto Album=model_->Keys().indexOf("tag.album");
            if (Album>=0) {
                auto* Group=Menu->addAction(tr("앨범으로 묶기"));
                Group->setObjectName("tagGroupAlbum");
                Group->setCheckable(true);
                Group->setChecked(view_->groupColumnCount()>0);
                connect(Group,&QAction::triggered,this,[this,Album](bool On) {
                    group(On ? static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(int(Album))) : nullptr);
                });
            }
        });
        Bar->addWidget(overflow_);
        layout_=new SegmentedControl({tr("한 패널"),tr("두 패널")});
        layout_->setSegmentSize(SegmentedControl::Compact);
        layout_->setCurrentIndex(0);
        connect(layout_,&SegmentedControl::currentIndexChanged,this,[this](int I){emit detailRequested(I==1);});
        Bar->addWidget(layout_);
    }

    void TagView::updateKinds()
    {
        const QStringList Categories{tr("전체"),tr("오디오"),tr("사진"),tr("동영상"),tr("기타")};
        for (int K=0;K<=4;++K) {
            const int Count=model_->Count(Kind(K));
            auto* B=kinds_->button(K);
            // 한 종류뿐이면 '전체'와 같은 목록이므로 따로 보이지 않는다.
            const bool Shown=Count && (!K || Count!=model_->Count(Kind::All));
            B->setText(Shown ? Categories[K]+" "+QString::number(Count) : QString{});
            if (!Shown) B->hide();
        }
        if (!kinds_->checkedButton() || kinds_->checkedButton()->text().isEmpty()) {
            kinds_->button(0)->setChecked(true);
            static_cast<KindFilter*>(proxy_)->Set(Kind::All);
        }
    }

    bool TagView::VideoLookup() const
    {
        return Targets(Kind::Audio).isEmpty() && (!Targets(Kind::Video).isEmpty() || model_->ColumnKind()==Kind::Video);
    }

    void TagView::fitSearch()
    {
        const auto Metrics=search_->fontMetrics();
        const bool Open=search_->hasFocus() || !search_->text().isEmpty();
        // 글자가 말줄임되지 않도록 입력 칸의 안쪽 여백은 스타일이 정한 만큼 더한다.
        const int Padding=search_->sizeHint().width()-17*Metrics.horizontalAdvance('x');
        const int Width=Open ? 160 : Metrics.horizontalAdvance(search_->placeholderText())+qMax(20,Padding+2);
        if (search_->width()==Width && search_->minimumWidth()==Width) return;
        search_->setFixedWidth(Width);
        if (layout_) fitToolbar();
    }

    void TagView::fitToolbar()
    {
        if (!strip_ || !layout_) return;
        int Available=width()-layout_->sizeHint().width()-overflow_->sizeHint().width()-2*ToolGap-17-ToolGap;
        auto* Lookup=strip_->findChild<QAbstractButton*>("tagLookupAction");
        if (Lookup) Available-=Lookup->sizeHint().width()+ToolGap;
        const bool Show=Available>=search_->minimumWidth()+buttons_[0]->sizeHint().width()+buttons_[1]->sizeHint().width()+3*ToolGap;
        search_->setVisible(Show);
        if (Show) Available-=search_->minimumWidth()+ToolGap;
        // Keep the active kind next to the filter before spending space on transformations.
        const auto Fit=[&](QAbstractButton* B) {
            if (B->text().isEmpty()) return;
            const int Width=B->sizeHint().width()+ToolGap;
            B->setVisible(Available>=Width);
            if (Available>=Width) Available-=Width;
        };
        if (Lookup) Lookup->show();
        Fit(buttons_[0]);
        Fit(buttons_[1]);
        for (auto* B : buttons_) if (B->isCheckable() && B->isChecked()) Fit(B);
        for (auto* B : buttons_) if (B->isCheckable() && !B->isChecked()) Fit(B);
    }

    void TagView::fitColumns()
    {
        if (!view_ || closing_) return;
        const QFontMetrics Header(view_->options().columnFont());
        Qtitan::GridTableColumn* Title=nullptr;
        view_->beginUpdate();
        for (int I=0;I<model_->columnCount();++I) {
            const auto Key=model_->Keys()[I];
            auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
            if (!C) continue;
            if (defaults_.contains(Key) && C->width()!=defaults_[Key]) resized_.insert(Key);
            if (resized_.contains(Key)) continue;
            int Width=Header.horizontalAdvance(model_->headerData(I,Qt::Horizontal).toString())+46;
            if (Key=="tag.rating") Width=qMax(Width,Header.height()*5+10);
            else {
                const int Max=I ? 220 : 310;
                for (int Row=0;Row<qMin(64,model_->rowCount());++Row) {
                    const auto At=model_->index(Row,I);
                    const QFontMetrics Metrics(qvariant_cast<QFont>(At.data(Qt::FontRole)));
                    Width=qMax(Width,qMin(Max,Metrics.horizontalAdvance(At.data().toString())+(I ? 20 : 44)));
                }
            }
            if (Key=="tag.title") Title=C;
            C->setWidth(Width);
            defaults_[Key]=C->width();
        }
        // 넓은 자리에서 오른쪽이 비지 않도록 남는 너비를 제목에 준다. 사용자가 맞춘 너비는 건드리지 않는다.
        if (Title && Title->isVisible() && !view_->groupColumnCount()) {
            int Used=0;
            for (auto* C=view_->getFirstColumn();C;C=view_->getNextColumn(C)) Used+=C->width();
            if (const int Rest=grid_->viewport()->width()-Used-2;Rest>0) {
                Title->setWidth(Title->width()+Rest);
                defaults_["tag.title"]=Title->width();
            }
        }
        view_->endUpdate();
    }

    void TagView::resizeEvent(QResizeEvent* Event)
    {
        CViewT::resizeEvent(Event);
        fitToolbar();
        if (view_ && Event->oldSize().width()!=width() && !widths_.isActive()) widths_.start(60);
    }

    void TagView::filter(int K)
    {
        fitToolbar();
        view_->deselectAll();
        static_cast<KindFilter*>(proxy_)->Set(Kind(K));
        Select({});
    }

    void TagView::Publish(const QString& Folder,QList<TagRow> Rows,QWidget* Grid,const QString& Focus)
    {
        if (closing_) return;
        const bool Same=folder_.compare(Folder,Qt::CaseInsensitive)==0;
        const auto Saved=CaptureState();
        auto Sets=Grid->property("tagColumnSets").toJsonObject();
        auto Columns=Saved;
        Columns.remove("layout");
        Sets[Saved["columnSet"].toString()]=Columns;
        Grid->setProperty("tagColumnSets",Sets);
        QStringList Pick;
        QString Cursor=Focus,Sort,Group;
        auto Order=Qtitan::SortNone;
        const auto PreviousMessage=message_;
        if (Same) {
            if (marked_) for (int I : selected_) Pick.append(model_->Row(I).path_);
            if (Cursor.isEmpty() && cursor()>=0) Cursor=model_->Row(cursor()).path_;
            for (int I=0;I<model_->columnCount();++I) {
                auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
                if (!C) continue;
                if (C->groupIndex()>=0) Group=model_->Keys()[I];
                if (C->sortOrder()!=Qtitan::SortNone) { Sort=model_->Keys()[I]; Order=C->sortOrder(); }
            }
        } else {
            if (Cursor.isEmpty() && QFileInfo(folder_).absolutePath().compare(Folder,Qt::CaseInsensitive)==0) Cursor=folder_;
            kinds_->button(0)->setChecked(true);
            static_cast<KindFilter*>(proxy_)->Set(Kind::All);
        }
        folder_=Folder;
        ++generation_;
        artStop_.request_stop();
        marked_=0;
        selected_.clear();
        message_.clear();
        waitingField_.clear();
        selectionTimer_.stop();
        view_->deselectAll();
        view_->clearGrouping();
        view_->setModel(nullptr);
        view_->removeColumns();
        defaults_.clear();
        resized_.clear();
        model_->Publish(std::move(Rows),Same);
        updateKinds();
        view_->setModel(proxy_);
        for (int I=0;I<model_->columnCount();++I) addColumn(I);
        const auto Set=model_->Keys().join("|");
        const auto State=Sets[Set].toObject();
        RestoreState(State.contains("columnSet") ? State : QJsonObject{{"columns",State}});
        fitColumns();
        fitToolbar();
        const auto Column=[this](const QString& Key) {
            const int I=int(model_->Keys().indexOf(Key));
            return I<0 ? nullptr : static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
        };
        if (auto* C=Column(Sort)) {
            model_->Order(int(model_->Keys().indexOf(Sort)),Order==Qtitan::SortDescending);
            C->setSortOrder(Order);
        }
        if (auto* C=Column(Group)) group(C);
        Select(Pick);
        for (int I=0;I<model_->rowCount() && !Cursor.isEmpty();++I) if (model_->Row(I).path_==Cursor) {
            const auto At=proxy_->mapFromSource(model_->index(I,0));
            if (At.isValid()) {
                const auto Row=view_->getRow(At);
                if (Row.isValid()) view_->setFocusedRowIndex(Row.rowIndex(),Qt::ControlModifier);
            }
            break;
        }
        selection();
        if (selected_.isEmpty()) refresh();
        if (Same) {
            focusColumn(Saved["currentColumn"].toString(),Saved["columnPosition"].toInt());
            if (model_->MissingCount() && PreviousMessage==tr("원본 없음 %1개 제외").arg(model_->MissingCount())) Report(PreviousMessage);
        }
    }

    void TagView::Select(const QStringList& Paths)
    {
        if (quick_) {
            for (int I=0;I<model_->rowCount();++I) selected_.append(I);
            refresh();
            return;
        }
        QSet<QString> Pick;
        for (const auto& Path : Paths) Pick.insert(QDir::cleanPath(QDir::fromNativeSeparators(Path)));
        view_->beginUpdate();
        view_->deselectAll();
        int Focus=-1;
        for (int I=0;I<proxy_->rowCount() && !Pick.isEmpty();++I) {
            const auto At=proxy_->index(I,0);
            if (!selectable(At) || !Pick.contains(model_->Row(At.data(Qt::UserRole).toInt()).path_)) continue;
            const auto R=view_->getRow(At);
            if (!R.isValid()) continue;
            if (Focus<0) Focus=R.rowIndex();
            view_->selectRow(R.rowIndex(),Qtitan::Select);
        }
        view_->endUpdate();
        if (proxy_->rowCount()) view_->setFocusedRowIndex(qMax(0,Focus),Qt::ControlModifier);
        selection();
    }

    bool TagView::selectable(const QModelIndex& Index) const
    {
        return Index.isValid() && model_->Row(Index.data(Qt::UserRole).toInt()).name_!="..";
    }

    void TagView::selection()
    {
        if (closing_ || !view_) return;
        QList<int> Rows;
        if (view_->selection())
            for (const auto& Index : view_->selection()->selectedRowIndexes())
                if (selectable(Index)) Rows.append(Index.data(Qt::UserRole).toInt());
        const auto Cursor=view_->focusedRow();
        const auto Index=Cursor.isValid() ? Cursor.modelIndex(0) : QModelIndex{};
        const bool MarksChanged=marked_!=Rows.size();
        marked_=int(Rows.size());
        hasCursor_=selectable(Index);
        cursorSelected_=hasCursor_ && Rows.contains(Index.data(Qt::UserRole).toInt());
        if (!marked_ && hasCursor_) Rows.append(Index.data(Qt::UserRole).toInt());
        if (Rows==selected_ && generation_) {
            if (MarksChanged) emit selectionChanged();
            // Crossing a mark changes the status but must not rebind the editor.
            emit summaryChanged();
            return;
        }
        waitingField_.clear();
        message_.clear();
        selected_=Rows;
        refresh();
    }

    void TagView::BindForm(TagForm* Form)
    {
        // 두 칸 보기로 늦게 전환되어도 되살린 편집 위치와 미완성 입력을 넘긴다.
        const auto Input=active_ && !pending_ && Dirty() ? active_->CaptureInput() : QJsonObject{};
        if (active_) disconnect(active_,nullptr,this,nullptr);
        active_=Form;
        Form->setEnabled(!pending_);
        connect(Form,&TagForm::caretChanged,this,[this]{if (!pending_ && Dirty()) emit draftChanged();});
        if (!quick_) connect(Form,&TagForm::save,this,[this]{Save();});
        connect(Form,&TagForm::revert,this,[this]{if (quick_) emit finished(); else Revert();});
        connect(Form,&TagForm::artMenu,this,&TagView::ArtworkMenu);
        connect(Form,&TagForm::extract,this,[this]{ExtractArt();});
        connect(Form,&TagForm::replaceCover,this,[this]{
            const auto Rows=Targets(Kind::All,"tag.artwork");
            if (Rows.isEmpty()) return;
            const auto Art=model_->Row(Rows.first()).Value("tag.artwork");
            if (!Art.isEmpty()) changeArt(0,false,std::get<meta::BinaryRef>(Art.first().value_).id_);
        });
        connect(Form,&TagForm::removeCover,this,[this]{
            const auto Rows=Targets(Kind::All,"tag.artwork");
            if (Rows.isEmpty()) return;
            const auto Art=model_->Row(Rows.first()).Value("tag.artwork");
            if (!Art.isEmpty()) changeArt(0,true,std::get<meta::BinaryRef>(Art.first().value_).id_);
        });
        connect(Form,&TagForm::edited,this,&TagView::updateButtons);
        Form->Bind(selected_,true);
        if (!Input.isEmpty()) Form->RestoreInput(Input);
    }

    void TagView::refresh()
    {
        if (closing_) return;
        ++generation_;
        artStop_.request_stop();
        model_->Details(selected_);
        if (active_) active_->Bind(selected_,true);
        loadArtwork();
        updateButtons();
        emit selectionChanged();
    }

    bool TagView::Dirty() const { return pending_.has_value() || model_->Dirty() || (active_ && !active_->Valid()); }
    QString TagView::Status(QStringList* Warnings) const
    {
        QString Operation;
        const auto Key=active_ ? active_->CurrentField() : QString();
        if (rename_) Operation=tr("이름 바꾸기 = 대상 1개");
        else if (!Key.isEmpty()) Operation=tr("편집 중 · %1 · %2개 파일").arg(Caption(Key)).arg(Targets(Kind::All,Key).size());
        if (Warnings && !message_.isEmpty() && (excluded_ || message_==tr("원본 없음 %1개 제외").arg(model_->MissingCount())))
            Warnings->append(message_.section(" · ",-1));
        const auto Status=model_->Status(quick_ ? int(selected_.size()) : marked_,hasCursor_,cursorSelected_,
            int(Targets().size()),Operation,Warnings);
        return message_.isEmpty() ? Status : message_+" · "+Status;
    }
    void TagView::updateButtons()
    {
        const bool Modified=Dirty();
        if (!pending_ && (Modified || wasDirty_)) {
            wasDirty_=Modified;
            if (!Modified) recovery_->Clear();
            emit draftChanged();
        }
        if (active_) active_->SetDirty(!pending_ && model_->Dirty());
        if (buttons_.size()>=2) {
            buttons_[0]->setEnabled(!pending_ && !saving_ && model_->Dirty() && active_ && active_->Valid());
            buttons_[1]->setEnabled(!saving_ && Dirty());
            const bool Ready=!pending_ && !saving_ && active_ && active_->Valid() && !Targets().isEmpty();
            for (int I=2;I<=4;++I) buttons_[I]->setEnabled(Ready && (I!=4 || !Targets(Kind::All,"tag.track").isEmpty()));
            auto* Lookup=buttons_[5];
            const bool Video=VideoLookup();
            const bool Available=!pending_ && !Targets(Video ? Kind::Video : Kind::Audio).isEmpty();
            const auto Label=Video ? tr("작품 정보") : tr("매칭");
            if (Lookup->text()!=Label) { Lookup->setText(Label); fitToolbar(); }
            Lookup->setEnabled(Available);
            Lookup->setToolTip(Available ? QString() : (Video ? tr("작품 정보를 조회할 동영상 파일이 없습니다 · 선택 %1개") :
                tr("매칭할 오디오 파일이 없습니다 · 선택 %1개")).arg(selected_.size()));
        }
        emit summaryChanged();
    }

    void TagView::SetDetail(bool On)
    {
        detail_=On;
        if (layout_) {
            const QSignalBlocker Guard(layout_);
            layout_->setCurrentIndex(On ? 1 : 0);
        }
        form_->setVisible(!On);
        if (!On && active_!=form_) BindForm(form_);
        updateArtwork();
    }

    QString TagView::CurrentColumn() const
    {
        const int Index=view_ && view_->getColumnCount() ? view_->focusedColumnIndex() : -1;
        const auto* Column=Index>=0 && Index<view_->getColumnCount() ? view_->getColumn(Index) : nullptr;
        const auto* Binding=Column ? view_->getDataBinding(Column) : nullptr;
        return Binding ? model_->Keys().value(Binding->column()) : QString{};
    }

    void TagView::focusColumn(const QString& Key,int Position)
    {
        auto* Best=view_->getColumnByModelColumn(int(model_->Keys().indexOf(Key)));
        if (!Best || !Best->isVisible()) {
            Best=nullptr;
            for (auto* C=view_->getFirstColumn();C;C=view_->getNextColumn(C))
                if (!Best || qAbs(C->visualIndex()-Position)<qAbs(Best->visualIndex()-Position)) Best=C;
        }
        if (Best) view_->setFocusedColumnIndex(Best->index(),Qt::ControlModifier);
    }

    QJsonObject TagView::CaptureState() const
    {
        QJsonObject Columns,Custom;
        QJsonArray Hidden;
        if (view_ && view_->getColumnCount()) for (int I=0;I<model_->columnCount();++I) {
            const auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
            const auto Key=model_->Keys().value(I);
            if (C) {
                Columns[Key]=C->width();
                if (!C->isVisible()) Hidden.append(Key);
                if (resized_.contains(Key) || C->width()!=defaults_.value(Key)) Custom[Key]=C->width();
            }
        }
        const int Focus=view_ && view_->getColumnCount() ? view_->focusedColumnIndex() : -1;
        const auto* Current=Focus>=0 && Focus<view_->getColumnCount() ? view_->getColumn(Focus) : nullptr;
        return {{"kind","tag"},{"layout",detail_ ? "two" : "one"},{"columns",Columns},{"customWidths",Custom},
            {"columnSet",model_->Keys().mid(0,model_->DefaultCount()).join("|")},{"currentColumn",CurrentColumn()},
            {"hidden",Hidden},{"extra",QJsonArray::fromStringList(model_->Keys().mid(model_->DefaultCount()))},
            {"columnPosition",Current ? Current->visualIndex() : 0}};
    }

    void TagView::RestoreState(const QJsonObject& State)
    {
        if (!view_) return;
        const auto Set=model_->Keys().mid(0,model_->DefaultCount()).join("|");
        const bool Same=State["columnSet"].toString(Set)==Set;
        if (Same) {
            for (const auto& Extra : State["extra"].toArray())
                if (model_->AppendField(Extra.toString())) addColumn(model_->columnCount()-1);
            for (const auto& Hidden : State["hidden"].toArray()) {
                const int I=int(model_->Keys().indexOf(Hidden.toString()));
                if (I>0) view_->getColumnByModelColumn(I)->setVisible(false);
            }
        }
        const auto Widths=Same ? State["customWidths"].toObject(State["columns"].toObject()) : QJsonObject{};
        for (int I=0;I<model_->columnCount();++I) {
            const auto W=Widths[model_->Keys()[I]].toInt();
            if (W>=24 && W<=4096) {
                resized_.insert(model_->Keys()[I]);
                static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I))->setWidth(W);
            }
        }
        if (State.contains("currentColumn")) focusColumn(State["currentColumn"].toString(),State["columnPosition"].toInt());
        if (State["layout"]=="two") QTimer::singleShot(0,this,[this]{emit detailRequested(true);});
    }

    void TagView::ApplyColorScheme(const TyColorScheme& Colors)
    {
        setFont(Colors.Dialog_Font);
        model_->SetListFont(Colors.FileList_Font, Colors.otherColumnPx_, Colors.otherColumnFamily_);
        if (grid_) {
            grid_->setFont(Colors.FileList_Font);
            auto& Options = view_->options();
            Options.setColumnFont(Colors.headerFont_);
            Options.setGroupRowFont(Colors.headerFont_);
            const int Height = QFontMetrics(Colors.headerFont_).height();
            Options.setColumnHeight(qMax(24, Height + 4));
            Options.setGroupRowHeight(Height + 12);
            fitListRows(view_);
            fitColumns();
        }
    }

    void TagView::EnsureKeyboardFocusOnView() const
    {
        if (grid_) grid_->viewport()->setFocus(Qt::OtherFocusReason);
        else if (active_) active_->FocusFirst();
    }

    bool TagView::eventFilter(QObject* Watched,QEvent* Event)
    {
        if (!grid_) return CViewT::eventFilter(Watched,Event);
        if (Watched==search_) {
            if (Event->type()==QEvent::FocusIn || Event->type()==QEvent::FocusOut) QTimer::singleShot(0,this,&TagView::fitSearch);
            return false;
        }
        if (Watched==rename_) {
            if (Event->type()==QEvent::FocusOut && !submitting_) FinishRename(ui::InlineRenameResult::Cancelled);
            if (Event->type()!=QEvent::ShortcutOverride && Event->type()!=QEvent::KeyPress) return false;
            const auto Key=static_cast<QKeyEvent*>(Event)->key();
            if (Key!=Qt::Key_Escape && Key!=Qt::Key_Up && Key!=Qt::Key_Down && Key!=Qt::Key_Return && Key!=Qt::Key_Enter) return false;
            Event->accept();
            if (Event->type()==QEvent::ShortcutOverride || submitting_) return true;
            if (Key==Qt::Key_Escape) FinishRename(ui::InlineRenameResult::Cancelled);
            else {
                const auto& R=model_->Row(renameRow_);
                const int Next=Key==Qt::Key_Up ? neighbor(-1) : Key==Qt::Key_Down ? neighbor(1) : -1;
                neighbor_=Next<0 ? -1 : view_->getRow(Next).modelIndex(0).data(Qt::UserRole).toInt();
                if (rename_->text()==R.name_) FinishRename(ui::InlineRenameResult::Completed);
                else {
                    submitting_=true;
                    rename_->setReadOnly(true);
                    emit renameRequested(R.path_,rename_->text());
                }
            }
            return true;
        }
        if (Event->type()==QEvent::ContextMenu && static_cast<QContextMenuEvent*>(Event)->reason()==QContextMenuEvent::Keyboard) {
            if (!keyboardMenu_.isValid() || keyboardMenu_.elapsed()>400) {
                selection();
                rowMenu(grid_->viewport()->mapToGlobal(currentCell().bottomLeft()),cursor()<0);
            }
            return true;
        }
        const hc::ui::FileRowSelection Selection(view_);
        const auto Range=[&](int First,int Last,Qtitan::SelectionOperation Op) {
            Selection.SelectRange(First,Last,Op,[this](const QModelIndex& Index){return selectable(Index);},
                [this](int I){return view_->getRow(I);});
        };
        if (Watched==grid_->viewport() && Event->type()==QEvent::MouseButtonDblClick) {
            const auto* Mouse=static_cast<QMouseEvent*>(Event);
            const auto Hit=grid_->hitInfo(Mouse->position().toPoint());
            if (Mouse->button()==Qt::LeftButton && Hit.info()==Qtitan::GridHitInfo::Cell && Hit.row().isValid()) {
                view_->setFocusedRowIndex(Hit.row().rowIndex(),Qt::ControlModifier);
                openFile();
                return true;
            }
        }
        if (Watched==grid_->viewport() && Event->type()==QEvent::MouseButtonPress) {
            const auto* Mouse=static_cast<QMouseEvent*>(Event);
            const auto Hit=grid_->hitInfo(Mouse->position().toPoint());
            if (Mouse->button()==Qt::RightButton) {
                menuPoint_=Mouse->globalPosition().toPoint();
                shellMenu_=Mouse->modifiers().testFlag(Qt::ShiftModifier);
            }
            Selection.Click(*Mouse,Hit,Range);
            if (Mouse->button()==Qt::LeftButton && Hit.info()==Qtitan::GridHitInfo::Cell)
                view_->setFocusedColumnIndex(Hit.columnIndex(),Qt::ControlModifier,Qtitan::GridEditor::OtherMouseEvents);
        }
        if (Event->type()==QEvent::ShortcutOverride || Event->type()==QEvent::KeyPress) {
            const auto* K=static_cast<QKeyEvent*>(Event);
            const auto Modifiers=K->modifiers() & ~Qt::KeypadModifier;
            const bool Horizontal=K->key()==Qt::Key_Left || K->key()==Qt::Key_Right;
            const bool Toggle=Modifiers==Qt::NoModifier && (K->key()==Qt::Key_Space || K->key()==Qt::Key_Insert);
            if (Toggle || (Horizontal ? Modifiers==Qt::NoModifier : Selection.NavigationKey(K->keyCombination()))) {
                Event->accept();
                if (Event->type()==QEvent::ShortcutOverride) return true;
                if (Toggle) {
                    const auto Row=view_->focusedRow();
                    Selection.ToggleAndAdvance(Row,Row.isValid() && selectable(Row.modelIndex(0)),true,[](bool){});
                } else if (Horizontal) {
                    const auto* Current=static_cast<Qtitan::GridColumn*>(view_->getColumn(view_->focusedColumnIndex()));
                    const auto* Next=K->key()==Qt::Key_Right ? view_->getNextColumn(Current) : view_->getPrevColumn(Current);
                    if (Next) view_->setFocusedColumnIndex(Next->index(),Qt::ControlModifier);
                } else Selection.InvertAlongNavigation(K->keyCombination(),Range);
                return true;
            }
            if (K->key()==Qt::Key_F5 || K->key()==Qt::Key_F6 || K->key()==Qt::Key_F8) {
                Event->accept();
                return true;
            }
        }
        return CViewT::eventFilter(Watched,Event);
    }

    void TagView::addColumn(int I)
    {
        // The initial model has auto creation off. Later columnsInserted signals
        // still create a Qtitan column and binding, which must not be duplicated.
        auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
        if (!C) C=static_cast<Qtitan::GridTableColumn*>(view_->addColumn(I,model_->headerData(I,Qt::Horizontal).toString()));
        C->setAutoWidth(false);
        C->setMinWidth(36);
        if (model_->Keys()[I]=="tag.rating") {
            C->setEditorType(Qtitan::GridEditor::DelegateAdapter);
            auto* Repository=static_cast<Qtitan::GridDelegateAdapterEditorRepository*>(C->editorRepository());
            Repository->setDelegate(new RatingDelegate(Repository));
        }
        // 자릿수를 견주는 값은 오른쪽에 맞춘다.
        const auto Field=model_->Keys()[I];
        const auto* Kind=Definition(Field);
        const bool Numeric=Field!="tag.rating" && (Field.endsWith("duration") || (Kind && (Kind->type_==meta::Type::Integer || Kind->type_==meta::Type::Real)));
        hc::ui::SetColumnAlignment(C,(Numeric ? Qt::AlignRight : Qt::AlignLeft)|Qt::AlignVCenter);
        C->dataBinding()->setSortRole(Qt::ItemDataRole(TagGridModel::SortRole));
        C->setMenuButtonVisible(false);
        C->setHidingEnabled(I!=0);
    }

    void TagView::rowMenu(QPoint Point,bool Empty)
    {
        auto* Panel=parentWidget();
        while (Panel && !qobject_cast<CmpPanel*>(Panel)) Panel=Panel->parentWidget();
        auto* Owner=qobject_cast<CmpPanel*>(Panel);
        fm::ui::Menu Menu(window());
        Menu.setObjectName(Empty ? "tagEmptyMenu" : "tagRowMenu");
        auto* Manager=TyStCommandMgr::GetInstance();
        const auto Scoped=Manager->RetrieveForScope(ui::InputScope::TagView);
        const auto Global=Manager->Retrieve();
        const auto Label=[&](QString Text,const QString& Id) {
            const auto Keys=ui::CommandKeys(Id.startsWith("hc.tagView.") ? Scoped : Global,Id);
            if (!Keys.isEmpty()) Text+="\t"+Keys.first().toString(QKeySequence::NativeText);
            else if (Id=="hc.tag.save") Text+="\t"+defaults::edit::Shortcut("file.save");
            return Text;
        };
        const auto Command=[&](const QString& Text,const QString& Id) {
            auto* A=Menu.addAction(Label(Text,Id),this,[Owner,Id]{Invoke(Owner,Id,{});});
            A->setObjectName(Id);
            A->setEnabled(CanInvoke(Owner,Id));
            return A;
        };
        if (!Empty) {
            Menu.addAction(Label(tr("열기"),"hc.tagView.open"),this,&TagView::openFile);
            if (cursor()>=0 && (model_->Row(cursor()).kind_==Kind::Parent || Targets().isEmpty())) {
                if (model_->Row(cursor()).kind_!=Kind::Parent && !model_->Row(cursor()).missing_) {
                    Menu.addAction(tr("Windows 메뉴…\tShift+오른쪽 클릭"),this,[this,Point]{fileAction("shell",Point);});
                    Menu.addAction(Label(tr("속성"),"hc.tagView.properties"),this,[this]{fileAction("properties");});
                }
                Menu.exec(Point);
                return;
            }
            Menu.addAction(Label(tr("이 칸 편집"),"hc.tagView.edit"),this,&TagView::editCell);
            Menu.addSeparator();
        }
        Command(tr("저장"),"hc.tag.save");
        Command(tr("변경 되돌리기"),"hc.tag.revert");
        Menu.addSeparator();
        if (!Empty) Command(tr("태그 복사"),"hc.tag.copy");
        Command(tr("태그 붙여넣기…"),"hc.tag.paste");
        if (Empty) {
            Menu.addAction(tr("모두 선택"),this,[this] {
                ui::FileRowSelection(view_).SelectRange(0,view_->getRowCount()-1,Qtitan::Select,
                    [this](const QModelIndex& At){return selectable(At);},[this](int I){return view_->getRow(I);});
                selection();
            });
        } else {
            const int Column=int(model_->Keys().indexOf(CurrentColumn()));
            const auto Text=model_->index(cursor(),Column).data().toString();
            Menu.addAction(tr("‘%1’ 값 복사").arg(model_->headerData(Column,Qt::Horizontal).toString()),
                this,[Text]{QGuiApplication::clipboard()->setText(Text);});
            Menu.addSeparator();
            Menu.addAction(tr("파일 이름 → 태그…"),this,[this]{emit transformRequested(0);});
            Menu.addAction(tr("태그 → 이름…"),this,[this]{emit transformRequested(1);});
            const bool Audio=!Targets(Kind::Audio).isEmpty(),Video=!Targets(Kind::Video).isEmpty();
            if (!Targets(Kind::All,"tag.track").isEmpty()) Menu.addAction(tr("자동 번호…"),this,[this]{emit transformRequested(2);});
            if (Video) Command(tr("작품 정보…"),"hc.tag.workInfo");
            if (Audio) Command(tr("매칭…"),"hc.tag.lookup");
            Menu.addSeparator();
            auto* Art=Menu.addMenu(tr("아트워크"));
            artworkActions(*Art);
            Art->setEnabled(Audio || Video);
        }
        Menu.addSeparator();
        auto* Detail=Command(tr("두 패널로 보기"),"hc.tag.detail");
        Detail->setCheckable(true);
        Detail->setChecked(detail_);
        if (!Empty) {
            Menu.addAction(tr("파일 목록에서 보기"),this,[this]{fileAction("reveal");});
            Menu.addAction(tr("Windows 메뉴…\tShift+오른쪽 클릭"),this,[this,Point]{fileAction("shell",Point);});
            Menu.addAction(Label(tr("속성"),"hc.tagView.properties"),this,[this]{fileAction("properties");});
        }
        Menu.exec(Point);
    }

    void TagView::headerMenu(QPoint Point,int Column)
    {
        if (Column<0 || Column>=model_->columnCount()) return;
        const auto Key=model_->Keys()[Column];
        auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Column));
        fm::ui::Menu Menu(window());
        Menu.setObjectName("tagHeaderMenu");
        const auto Sort=[this,C](Qtitan::SortOrder Order) {
            view_->beginUpdate();
            if (Order!=Qtitan::SortNone) clearSorting();
            C->setSortOrder(Order);
            view_->endUpdate();
        };
        Menu.addAction(fm::style::themedGlyphIcon(fm::style::Glyph::SortAscending,&Menu),tr("오름차순 정렬"),this,[Sort]{Sort(Qtitan::SortAscending);});
        Menu.addAction(fm::style::themedGlyphIcon(fm::style::Glyph::SortDescending,&Menu),tr("내림차순 정렬"),this,[Sort]{Sort(Qtitan::SortDescending);});
        Menu.addAction(tr("정렬 해제"),this,[Sort]{Sort(Qtitan::SortNone);})->setEnabled(C->sortOrder()!=Qtitan::SortNone);
        Menu.addSeparator();
        const QStringList Groups{"tag.artist","tag.album","tag.albumArtist","tag.year","tag.genre","tag.disc","format"};
        Menu.addAction(tr("이 열로 묶기"),this,[this,C] {
            group(C);
        })->setEnabled(Groups.contains(Key));
        Menu.addAction(tr("묶음 해제"),this,[this]{group(nullptr);})->setEnabled(view_->groupColumnCount()>0);
        Menu.addSeparator();
        Menu.addAction(tr("이 열 너비 맞춤"),this,[this,Key] {
            resized_.remove(Key);
            defaults_.remove(Key);
            fitColumns();
        });
        Menu.addAction(tr("모든 열 너비 맞춤"),this,[this] {
            resized_.clear();
            defaults_.clear();
            fitColumns();
        });
        Menu.addAction(tr("열 너비 초기화"),this,[this] {
            resized_.clear();
            defaults_.clear();
            fitColumns();
        });
        Menu.addSeparator();
        const auto Title=[this](int I){return model_->headerData(I,Qt::Horizontal).toString();};
        Menu.addAction(tr("‘%1’ 열 숨기기").arg(Title(Column)),this,[C]{C->setVisible(false);})->setEnabled(Column!=0);
        auto* Show=Menu.addMenu(tr("열 표시"));
        for (int I=0;I<model_->columnCount();++I) {
            auto* Item=view_->getColumnByModelColumn(I);
            auto* A=Show->addPersistentCheck(I ? Title(I) : tr("%1\t항상").arg(Title(I)),Item->isVisible());
            A->setObjectName(model_->Keys()[I]);
            A->setEnabled(I!=0);
            connect(A,&QAction::triggered,this,[Item](bool On){Item->setVisible(On);});
        }
        Show->addSeparator();
        auto* More=Show->addMenu(tr("다른 필드"));
        const auto Extra=model_->ExtraFields();
        const auto Type=model_->ColumnKind();
        if (!Extra.isEmpty()) More->addSection(Type==Kind::Photo ? tr("사진 확장 필드") :
            Type==Kind::Video ? tr("동영상 확장 필드") : tr("오디오 확장 필드"));
        for (const auto& Field : Extra) {
            More->addAction(Caption(Field),this,[this,Field] {
                if (!model_->AppendField(Field)) return;
                addColumn(model_->columnCount()-1);
                fitColumns();
            })->setObjectName(Field);
        }
        More->setEnabled(!Extra.isEmpty());
        Show->addSeparator();
        Show->addAction(tr("기본 열로 되돌리기"),this,&TagView::restoreColumns);
        Menu.exec(Point);
    }

    void TagView::group(Qtitan::GridTableColumn* Column)
    {
        view_->clearGrouping();
        // Keep navigation rows outside the groups, just like the file grid.
        for (int I=0;I<proxy_->rowCount();++I) {
            const auto At=proxy_->index(I,0);
            if (!model_->Row(At.data(Qt::UserRole).toInt()).Directory()) break;
            view_->modelController()->setIndexPinnedPosition(At,Column ? Qtitan::AtBeginning : Qtitan::AtNone);
        }
        if (Column) {
            Column->dataBinding()->setGroupingRoles(Qt::DisplayRole,Qt::DisplayRole,Qt::DisplayRole);
            Column->setGroupIndex(0);
            view_->expandAll();
        }
    }

    void TagView::clearSorting()
    {
        for (int I=0;I<model_->columnCount();++I) {
            auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
            if (C && C->sortOrder()!=Qtitan::SortNone) C->setSortOrder(Qtitan::SortNone);
        }
    }

    void TagView::restoreColumns()
    {
        view_->beginUpdate();
        group(nullptr);
        clearSorting();
        model_->ResetFields();
        for (int I=0;I<model_->columnCount();++I) {
            auto* C=view_->getColumnByModelColumn(I);
            C->setVisible(true);
            C->setVisualIndex(I);
        }
        view_->endUpdate();
        resized_.clear();
        defaults_.clear();
        fitColumns();
    }

    int TagView::cursor() const
    {
        const auto Row=view_->focusedRow();
        const auto Index=Row.isValid() ? Row.modelIndex(0) : QModelIndex{};
        return Index.isValid() ? Index.data(Qt::UserRole).toInt() : -1;
    }

    QRect TagView::currentCell() const
    {
        for (const auto& Hit : grid_->hitInfoAll())
            if (Hit.info()==Qtitan::GridHitInfo::Cell && Hit.row().rowIndex()==view_->focusedRowIndex()
                && Hit.columnIndex()==view_->focusedColumnIndex()) return Hit.rect().intersected(grid_->viewport()->rect());
        return {};
    }

    void TagView::FocusEditor(const QString& Field)
    {
        if (!active_) return;
        if (detail_) emit tabRequested(0,false);
        const auto Key=Field.isEmpty() ? lastField_ : Field;
        waitingField_.clear();
        if (!Key.isEmpty() && active_->FocusField(Key)) return;
        for (int I : Targets()) if (!model_->Row(I).detailed_) {
            waitingField_=Key.isEmpty() ? QStringLiteral("tag.title") : Key;
            return;
        }
        active_->FocusFirst();
    }

    void TagView::focusList()
    {
        waitingField_.clear();
        const int I=int(model_->Keys().indexOf(lastField_));
        if (I>=0) {
            auto* Column=view_->getColumnByModelColumn(I);
            if (Column && Column->isVisible()) view_->setFocusedColumnIndex(Column->index(),Qt::ControlModifier);
        }
        EnsureKeyboardFocusOnView();
    }

    void TagView::moveFile(int Delta)
    {
        const int Next=neighbor(Delta);
        if (Next<0) return;
        view_->deselectAll();
        view_->setFocusedRowIndex(Next,Qt::ControlModifier);
        selection();
        FocusEditor();
    }

    int TagView::neighbor(int Delta) const
    {
        for (int I=view_->focusedRowIndex()+Delta;I>=0 && I<view_->getRowCount();I+=Delta) {
            const auto Row=view_->getRow(I);
            if (Row.isValid() && selectable(Row.modelIndex(0))) return I;
        }
        return -1;
    }

    void TagView::openFile()
    {
        const int I=cursor();
        if (I<0 || model_->Row(I).missing_) return;
        const auto& R=model_->Row(I);
        if (R.Directory()) emit folderRequested(R.path_);
        else QDesktopServices::openUrl(QUrl::fromLocalFile(R.path_));
    }

    bool TagView::HandleKey(QWidget* Target,QKeyEvent* Event,bool DetailPanel)
    {
        if (!grid_ || closing_ || saving_ || !active_ || rename_) return false;
        const bool List=Target==grid_ || Target==grid_->viewport();
        if (!List && !DetailPanel && !active_->isAncestorOf(Target)) return false;
        auto Key=Event->keyCombination();
        if (Key.key()==Qt::Key_Backtab) Key=Qt::SHIFT|Qt::Key_Tab;
        if (Key.key()==Qt::Key_Enter) Key=QKeyCombination(Key.keyboardModifiers() & ~Qt::KeypadModifier,Qt::Key_Return);
        auto* Manager=TyStCommandMgr::GetInstance();
        if (List) {
            auto Command=QString(Manager->Retrieve().value(Key));
            if (Command.isEmpty() && Key==QKeyCombination(Qt::Key_Backspace)) Command="hc.navigate.parent";
            if (Command=="hc.navigate.favorites" || Command=="hc.navigate.path") {
                Event->accept();
                if (Event->type()==QEvent::KeyPress) Manager->ProcessKeyPressEvent(this, Event,{});
                return true;
            }
            if (Command=="hc.navigate.parent" || Command=="hc.navigate.back" || Command=="hc.navigate.forward"
                || Command=="hc.navigate.refresh" || Command=="hc.navigate.forceRefresh" || Command.startsWith("hc.navigate.gotoDrive")
                || Command.startsWith("hc.tag.")) {
                Event->accept();
                if (Event->type()==QEvent::KeyPress && Manager->Bridge()) { selection(); Manager->Bridge()->ExecuteFrom(this, Command); }
                return true;
            }
        }
        const auto Keys=Manager->RetrieveForScope(ui::InputScope::TagView);
        const auto Id=QString(Keys.value(Key)).section('.',-1);
        const bool Step=Id=="nextField" || Id=="previousField";
        const bool Field=!active_->CurrentField().isEmpty();
        if (Id.isEmpty() || (!List && (Id=="edit" || Id=="menu" || Id=="properties"))
            || (List && (Id=="cancel" || Id=="next" || Id=="previous"))
            || (!Field && !List && (Step || Id=="open"))) return false;
        Event->accept();
        if (Event->type()==QEvent::ShortcutOverride) return true;
        if (List) selection();
        if (Field) lastField_=active_->CurrentField();
        if (Id.startsWith("tab")) {
            if (!detail_) emit detailRequested(true);
            emit tabRequested(Id.right(1).toInt()-1,!List);
        } else if (Id=="focus") {
            if (List) FocusEditor();
            else if (active_->ConfirmField()) focusList();
        } else if (Id=="edit") editCell();
        else if (Id=="cancel") {
            if (!active_->CancelField()) focusList();
        } else if (Step && List) {
            if (detail_) FocusEditor();
            else TyStCommandMgr::GetInstance()->InvokeCommand(this, "hc.panel.switch",{});
        } else if (Id=="open" && List) openFile();
        else if (Id=="properties") fileAction("properties");
        else if (Id=="menu") {
            const auto Cell=currentCell();
            rowMenu(grid_->viewport()->mapToGlobal(Cell.bottomLeft()),cursor()<0);
            keyboardMenu_.start();
        } else if (active_->ConfirmField()) {
            if (Step && !active_->StepField(Id=="nextField" ? 1 : -1)) focusList();
            if (Id=="next" || Id=="previous") moveFile(Id=="next" ? 1 : -1);
        }
        return true;
    }

    void TagView::fileAction(const QString& Id,const QPoint& Point)
    {
        QStringList Paths;
        if (Id=="reveal" && cursor()>=0) Paths.append(model_->Row(cursor()).path_);
        else for (int I : selected_) if (!model_->Row(I).missing_) Paths.append(model_->Row(I).path_);
        if (!Paths.isEmpty()) emit fileRequested(Id,Paths,Point);
    }

    void TagView::editCell()
    {
        if (selected_.isEmpty() || rename_) return;
        const auto Key=CurrentColumn();
        if (Key!="name") {
            const auto* F=Definition(Key);
            const auto Field=F && !F->technical_ ? Key : QStringLiteral("tag.title");
            if (!Targets(Kind::All,Field).isEmpty()) FocusEditor(Field);
            return;
        }
        for (int I : selected_) if (model_->Row(I).missing_) return;
        if (selected_.size()>1) {
            fileAction("hc.file.batchRename");
            return;
        }
        renameRow_=selected_.first();
        const auto Index=proxy_->mapFromSource(model_->index(renameRow_,0));
        if (!Index.isValid()) return;
        const auto Row=view_->getRow(Index);
        if (!Row.isValid()) return;
        view_->setFocusedRowIndex(Row.rowIndex(),Qt::ControlModifier);
        view_->scrollToIndex(Index,false);
        const auto Rect=currentCell();
        if (!Rect.isValid()) return;
        const auto Name=model_->Row(renameRow_).name_;
        rename_=new QLineEdit(Name,grid_->viewport());
        rename_->setObjectName("tagRename");
        rename_->setAccessibleName(tr("파일 이름 변경"));
        rename_->setGeometry(Rect.adjusted(1,0,-1,0));
        rename_->setFont(grid_->font());
        rename_->installEventFilter(this);
        rename_->show();
        rename_->setFocus(Qt::ShortcutFocusReason);
        const auto Options=settings::AppSettings().Read(settings::Section::Options).toObject();
        const bool Extension=Options["renameSelectExtension"].toBool(defaults::DefaultValue("options/renameSelectExtension").toBool());
        const auto Dot=Name.lastIndexOf('.');
        rename_->setSelection(0,int(Extension || Dot<=0 ? Name.size() : Dot));
    }

    void TagView::FinishRename(ui::InlineRenameResult Result)
    {
        if (Result==ui::InlineRenameResult::Detached) return;
        submitting_=false;
        if (!rename_ || closing_) return;
        if (Result==ui::InlineRenameResult::Failed) {
            rename_->setReadOnly(false);
            rename_->setFocus();
            rename_->selectAll();
            return;
        }
        const auto Path=model_->Row(renameRow_).path_;
        const auto Destination=QFileInfo(Path).dir().filePath(rename_->text());
        auto* Editor=rename_.data();
        rename_.clear();
        Editor->hide();
        Editor->deleteLater();
        EnsureKeyboardFocusOnView();
        if (Result!=ui::InlineRenameResult::Completed) return;
        if (Path!=Destination) Renamed({{Path,Destination}});
        if (neighbor_>=0) {
            const auto Next=proxy_->mapFromSource(model_->index(neighbor_,0));
            if (!Next.isValid()) return;
            const auto Row=view_->getRow(Next);
            if (!Row.isValid()) return;
            view_->deselectAll();
            view_->setFocusedRowIndex(Row.rowIndex(),Qt::ControlModifier);
            selection();
            editCell();
        }
    }

    void TagView::Renamed(const QHash<QString,QString>& Paths)
    {
        if (closing_) return;
        model_->Renamed(Paths);
        refresh();
    }

    bool TagView::RequestClose()
    {
        if (saving_ || submitting_ || batchJobs_) return false;
        if (!Dirty()) return true;
        auto Text=tr("저장하지 않은 변경이 있습니다. 저장하시겠습니까?");
        const int Missing=model_->MissingCount();
        if (Missing) Text+=tr("\n원본 없음 %1개는 저장할 수 없음 · 저장하면 해당 변경은 버립니다.").arg(Missing);
        const auto Answer=hc::ui::MessageDialog::question(this,tr("태그 편집"),Text,
            QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Cancel);
        if (Answer==QMessageBox::Discard) { Revert(); return true; }
        if (Answer!=QMessageBox::Save || !Save()) return false;
        if (Missing) Revert();
        return true;
    }

    void TagView::Revert()
    {
        bool Reload=model_->MissingCount()>0;
        for (int I=0;I<model_->rowCount();++I) Reload|=model_->Row(I).original_.state_==meta::ReadState::Stale;
        pending_.reset();
        if (active_) active_->setEnabled(true);
        recovery_->Clear();
        model_->Revert();
        message_.clear();
        refresh();
        if (Reload) emit reloadRequested();
    }

    bool TagView::saveRow(int I,meta::WriteOptions Options)
    {
        using namespace operations;
        const auto& Row=model_->Row(I);
        Options.artwork_=Row.images_;
        const auto Edit=settingsObject()["edit"].toObject();
        Options.keepId3v1_=Edit["keepV1"].toBool();
        Options.preserveTime_=Edit["preserveTime"].toBool(true);
        Options.thresholdGiB_=Edit["threshold"].toInt(2);
        Options.video_=meta::VideoPolicy(Edit["policy"].toInt());
        Options.confirmRange_=Edit["confirmRange"].toBool(true);
        Options.recoveryDays_=Edit["keepRecovery"].toInt()==1 ? Edit["recoveryDays"].toInt(7) : 0;
        Options.backupOriginal_=Edit["backup"].toBool();
        if (Row.kind_==Kind::Video && Options.confirmRange_ && Row.original_.key_.rev_.size_>=(qint64(Options.thresholdGiB_)<<30) &&
            (Options.video_==meta::VideoPolicy::PreferPadding || Options.video_==meta::VideoPolicy::PaddingOnly)) {
            Options.rangeApproved_=hc::ui::MessageDialog::question(this,tr("제자리 쓰기"),
                tr("%1 · 패딩 안에서 쓸 수 있으면 변경 범위를 먼저 백업하고 제자리에 쓰시겠습니까?").arg(Row.name_),
                QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)==QMessageBox::Yes;
            if (!Options.rangeApproved_) return false;
        }
        if (Row.extension_=="mp3" && (Edit["id3"].toInt() || Edit["removeApe"].toBool())) {
            Options.id3_=meta::SafeTagWriter::CompareId3(Row.original_.key_,Edit["id3"].toInt(),Edit["removeApe"].toBool());
            if (!Options.id3_) { explain(this,"tag-write-id3"); return false; }
            if (hc::ui::MessageDialog::question(this,tr("MP3 태그 변환 확인"),Row.name_+"\n"+Options.id3_->details_.join('\n'),
                    QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return false;
            Options.id3_->versionApproved_=Options.id3_->apeApproved_=true;
        }
        auto Jobs=FileJobService::Acquire(FileJobService::Events(),true,true,2);
        auto Task=meta::SafeTagWriter::Submit(*Jobs,Row.Changes(),std::move(Options));
        if (!Task.HasValue()) { explain(this,QString::fromStdString(Task.Failure().code_)); return false; }
        auto& Future=Task.Value().completion_;
        QProgressDialog Progress(tr("%1 태그를 저장하고 있습니다.").arg(Row.name_),{},0,0,this);
        hc::ui::InstallDialogOutline(&Progress);
        Progress.setWindowModality(Qt::ApplicationModal);
        // Saving on leave runs behind the program the user switched to.
        Progress.setAttribute(Qt::WA_ShowWithoutActivating,QGuiApplication::applicationState()!=Qt::ApplicationActive);
        Progress.setMinimumDuration(250);
        Progress.setValue(0);
        // Keep the shared file job scheduler responsive while an exit prompt
        // waits for the final verification. Closing is guarded by saving_.
        while (Future.wait_for(std::chrono::milliseconds(15))!=std::future_status::ready)
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents,10);
        Progress.close();
        const auto Snapshot=Future.get().snapshot_;
        if (Snapshot.state_!=JobState::Completed) {
            explain(this,Snapshot.error_ ? QString::fromStdString(Snapshot.error_->code_) : QString("tag-write-failed"));
            return false;
        }
        if (Row.pending_.contains("tag.genre")) {
            auto Recent=qApp->property("hc.tag.recentGenres").toStringList();
            for (const auto& Name : Strings(Row.Value("tag.genre"))) {
                Recent.removeAll(Name);
                Recent.prepend(Name);
            }
            qApp->setProperty("hc.tag.recentGenres",Recent.mid(0,24));
        }
        return true;
    }

    bool TagView::saveChanges(int I,const meta::WriteOptions& Options)
    {
        auto& Row=model_->Row(I);
        const bool Tags=!Row.pending_.isEmpty();
        if (Row.pendingLrc_.isEmpty()) {
            if (!saveRow(I,Options)) return false;
            model_->Reload(I);
            return true;
        }

        const auto Target=Row.LrcPath();
        const bool Replace=QFileInfo::exists(Target);
        if (Replace && hc::ui::MessageDialog::question(this,tr("싱크 가사 저장"),
            tr("%1 파일을 덮어쓰시겠습니까?").arg(QFileInfo(Target).fileName()),
            QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return false;

        // A sidecar-only change bypasses SafeTagWriter. Verify its audio source too.
        const auto& Key=Row.original_.key_;
        const auto Source=CreateFileW(QDir::toNativeSeparators(Row.path_).toStdWString().c_str(),FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        const auto Now=meta::OpenedKey(Source,Row.path_,Key.idSource_);
        if (Source!=INVALID_HANDLE_VALUE) CloseHandle(Source);
        if (!Now || Now->rev_!=Key.rev_ || Now->fileId_!=Key.fileId_ || Now->volumeSerial_!=Key.volumeSerial_) {
            explain(this,"tag-write-changed");
            return false;
        }
        const auto Failure=[this,Target](bool Saved=false) {
            hc::ui::MessageDialog::warning(this,tr("싱크 가사 저장"),(Saved ? tr("태그는 저장했습니다. ") : QString())+
                tr("%1 파일을 쓸 수 없습니다.").arg(QFileInfo(Target).fileName()));
            return false;
        };
        const auto Dest=QDir::toNativeSeparators(Target).toStdWString();
        const auto Attributes=GetFileAttributesW(Dest.c_str());
        if (Replace && (Attributes & (FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_READONLY)))
            return Failure();
        const auto Temp=QFileInfo(Target).dir().filePath(".hc-"+QUuid::createUuid().toString(QUuid::Id128)+".tmp");
        QFile File(Temp);
        if (!File.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return Failure();
        auto Cleanup=qScopeGuard([&]{File.remove();});
        const auto Bytes=Row.pendingLrc_.toUtf8();
        if (File.write(Bytes)!=Bytes.size() || !File.flush()) return Failure();
        File.close();
        if (Tags && !saveRow(I,Options)) return false;
        const auto From=QDir::toNativeSeparators(Temp).toStdWString();
        const bool Written=Replace ? ReplaceFileW(Dest.c_str(),From.c_str(),nullptr,0,nullptr,nullptr) :
            MoveFileExW(From.c_str(),Dest.c_str(),MOVEFILE_WRITE_THROUGH);
        if (Written) {
            Cleanup.dismiss();
            Row.pendingLrc_.clear();
        }
        // The audio and its sidecar are independent filesystem replacements.
        // Never re-submit an already committed tag when retrying a failed sidecar.
        if (Tags) model_->Reload(I);
        else model_->Notify(I);
        if (!Written) return Failure(Tags);
        emit lyricsSaved();
        return true;
    }

    bool TagView::Save()
    {
        if (pending_ || saving_ || submitting_ || !active_ || !active_->Valid()) return false;
        for (int I=0;I<model_->rowCount();++I) {
            const auto& R=model_->Row(I);
            if (!R.missing_ && R.Dirty() && (!R.detailed_ || R.original_.state_!=meta::ReadState::Hit)) {
                explain(this,"tag-write-changed");
                return false;
            }
        }
        if (!model_->Dirty()) return true;
        const auto Refresh=qScopeGuard([this]{updateButtons();});
        QScopedValueRollback Guard(saving_,true);
        if (!quick_ && !TagTransformDialog::Confirm(this)) return false;
        meta::WriteOptions Options;
        Options.run_=QUuid::createUuid().toString(QUuid::Id128);
        Options.config_=settings::Paths().directory_;
        for (int I=0;I<model_->rowCount();++I) {
            if (model_->Row(I).missing_) continue;
            if (model_->Row(I).pending_.contains("tag.photo.taken") ||
                model_->Row(I).pending_.contains(RawId({"exif","Photo","DateTimeOriginal"}))) {
                if (settingsObject()["edit"].toObject()["taken"].toInt()==1) {
                    hc::ui::MessageDialog::warning(this,tr("촬영 일시 변경"),tr("태그 관리 설정에서 촬영 일시 변경을 허용해 주세요."));
                    return false;
                }
                if (hc::ui::MessageDialog::question(this,tr("촬영 일시 변경"),tr("선택한 사진의 촬영 일시를 변경하시겠습니까?"),
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return false;
                break;
            }
        }
        for (int I=0;I<model_->rowCount();++I) {
            if (model_->Row(I).missing_ || !model_->Row(I).Dirty()) continue;
            Options.sequence_=I;
            if (!saveChanges(I,Options)) return false;
        }
        excluded_=false;
        message_=model_->MissingCount() ? tr("원본 없음 %1개 제외").arg(model_->MissingCount()) : QString();
        refresh();
        return true;
    }

    void TagView::loadArtwork()
    {
        if (!active_) return;
        active_->DisplayArt({},tr("아트워크"),false);
        const auto Rows=Targets(Kind::All,"tag.artwork");
        if (Rows.isEmpty()) return;
        QList<Pictures> Pending;
        for (int I : Rows) {
            const auto& R=model_->Row(I);
            if (!R.detailed_ || R.original_.state_!=meta::ReadState::Hit || !Supports(R.path_,"tag.artwork")) return;
            if (!R.artworkLoaded_) Pending.append(Pictures{I,R.original_.key_});
        }
        if (Pending.isEmpty()) { updateArtwork(); return; }
        artStop_=std::stop_source{};
        auto* Watcher=new QFutureWatcher<QList<Pictures>>(this);
        connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,G=generation_] {
            Watcher->deleteLater();
            if (G!=generation_ || closing_) return;
            for (const auto& P : Watcher->result()) {
                auto& R=model_->Row(P.row_);
                if (!P.refs_ || R.original_.key_!=P.key_) continue;
                R.artworkLoaded_=true;
                R.original_.fields_["tag.artwork"]=*P.refs_;
                R.images_=P.data_;
            }
            updateArtwork();
            emit selectionChanged();
        });
        Watcher->setFuture(QtConcurrent::run([Pending=std::move(Pending),Stop=artStop_.get_token()]() mutable {
            qint64 Cached=0;
            for (auto& P : Pending) {
                if (Stop.stop_requested()) break;
                P.refs_=meta::SafeTagWriter::Artwork(P.key_,&P.data_,Stop);
                for (const auto& Bytes : P.data_) Cached+=Bytes.size();
                if (Cached>(64<<20)) break;
            }
            return Pending;
        }));
    }

    void TagView::updateArtwork()
    {
        const auto Rows=Targets(Kind::All,"tag.artwork");
        if (!active_ || Rows.isEmpty()) return;
        const auto& First=model_->Row(Rows.first());
        const auto Art=First.Value("tag.artwork");
        for (int I : Rows) {
            const auto& R=model_->Row(I);
            if (!R.artworkLoaded_) { active_->DisplayArt({},tr("아트워크"),false); return; }
            // MP4 calls the same JPEG "Picture" that FLAC and ID3 label "Front Cover".
            const auto Images=R.Value("tag.artwork");
            if (!std::equal(Art.begin(),Art.end(),Images.begin(),Images.end(),[](const auto& A,const auto& B) {
                return std::get<meta::BinaryRef>(A.value_).sha256_==std::get<meta::BinaryRef>(B.value_).sha256_;
            })) {
                active_->DisplayArt({},tr("여러 표지"),true);
                return;
            }
        }
        if (Art.isEmpty()) { active_->DisplayArt({},tr("아트워크 없음"),true); return; }
        const auto& Ref=std::get<meta::BinaryRef>(Art.front().value_);
        auto Bytes=First.images_.value(Ref.sha256_);
        QBuffer Buffer(&Bytes);
        Buffer.open(QIODevice::ReadOnly);
        QImageReader Reader(&Buffer,Ref.mime_=="image/png" ? "png" : "jpeg");
        const auto Size=Reader.size();
        if (Size.isValid()) Reader.setScaledSize(Size.scaled(256,256,Qt::KeepAspectRatio));
        const auto Image=Reader.read();
        auto Info=(active_->Pane() ? tr("표지 %1장").arg(Art.size()) : Ref.id_.contains("back",Qt::CaseInsensitive) ? tr("뒤표지") : tr("앞표지"))+
            tr(" · %1×%2").arg(Size.width()).arg(Size.height());
        if (Rows.size()>1) Info+=tr("\n%1개 파일 같음").arg(Rows.size());
        active_->DisplayArt(Image,Info,true);
    }

    void TagView::ExtractArt(int Index)
    {
        const auto Rows=Targets(Kind::All,"tag.artwork");
        if (Rows.isEmpty()) return;
        const auto& R=model_->Row(Rows.first());
        const auto Items=R.Value("tag.artwork");
        if (Index<0 || Index>=Items.size()) return;
        const auto Ref=std::get<meta::BinaryRef>(Items[Index].value_);
        const auto Bytes=R.images_.value(Ref.sha256_);
        if (Bytes.isEmpty()) return;
        const auto Output=QFileDialog::getSaveFileName(this,tr("표지 추출"),Ref.mime_=="image/png" ? "cover.png" : "cover.jpg");
        if (Output.isEmpty()) return;
        for (int I=0;I<model_->rowCount();++I) if (QFileInfo(Output)==QFileInfo(model_->Row(I).path_)) {
            hc::ui::MessageDialog::warning(this,tr("표지 추출"),tr("원본과 다른 파일 이름을 선택하세요."));
            return;
        }
        QSaveFile File(Output);
        if (!File.open(QIODevice::WriteOnly) || File.write(Bytes)!=Bytes.size() || !File.commit())
            hc::ui::MessageDialog::warning(this,tr("표지 추출"),File.errorString());
    }

    void TagView::ArtworkMenu()
    {
        if (Targets(Kind::All,"tag.artwork").isEmpty()) return;
        fm::ui::Menu Menu(window());
        artworkActions(Menu);
        Menu.exec(QCursor::pos());
    }

    void TagView::artworkActions(fm::ui::Menu& Menu)
    {
        const auto Rows=Targets(Kind::All,"tag.artwork");
        if (Rows.isEmpty()) return;
        const auto& First=model_->Row(Rows.first());
        const auto Art=First.Value("tag.artwork");
        Menu.addAction(tr("앞표지 추가…"),this,[this]{changeArt(-1,false,"Front Cover");});
        if (!QStringList{"m4a","m4v","mp4","mov","mkv"}.contains(First.extension_))
            Menu.addAction(tr("뒤표지 추가…"),this,[this]{changeArt(-1,false,"Back Cover");});
        for (int I=0;I<Art.size();++I) {
            const auto Kind=std::get<meta::BinaryRef>(Art[I].value_).id_;
            Menu.addSeparator();
            Menu.addAction(tr("%1번 바꾸기…").arg(I+1),this,[this,I,Kind]{changeArt(I,false,Kind);});
            Menu.addAction(tr("%1번 추출…").arg(I+1),this,[this,I]{ExtractArt(I);});
            Menu.addAction(tr("%1번 삭제").arg(I+1),this,[this,I,Kind]{changeArt(I,true,Kind);});
        }
    }

    void TagView::changeArt(int Index,bool Remove,const QString& Side)
    {
        QByteArray Bytes,Hash;
        QString Mime;
        if (!Remove) {
            const auto Name=QFileDialog::getOpenFileName(this,tr("표지 고르기"),{},tr("표지 (*.jpg *.jpeg *.png)"));
            if (Name.isEmpty()) return;
            QFile F(Name);
            if (!F.open(QIODevice::ReadOnly) || F.size()>meta::limits::IndexReadBytes) { explain(this,"tag-write-picture"); return; }
            Bytes=F.readAll();
            Mime=Bytes.startsWith("\x89PNG") ? "image/png" : "image/jpeg";
            if (QImage::fromData(Bytes,Mime=="image/png" ? "png" : "jpeg").isNull()) { explain(this,"tag-write-picture"); return; }
            Hash=QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256);
        }
        QMap<int,Values> Changes;
        for (int I : Targets(Kind::All,"tag.artwork")) {
            const auto& R=model_->Row(I);
            if (!R.artworkLoaded_ || !Supports(R.path_,"tag.artwork")) return;
            auto Art=R.Value("tag.artwork");
            if (Index>=Art.size()) return;
            if (Remove) Art.removeAt(Index);
            else {
                const auto Kind=QStringList{"m4a","m4v","mp4","mov","mkv"}.contains(R.extension_) ? QString("Picture") : Side;
                const meta::TagValue New{meta::BinaryRef{Kind,Mime,Bytes.size(),Hash}};
                if (Index<0) {
                    if (R.extension_=="ape" || R.extension_=="wv") {
                        for (const auto& Item : Art) if (std::get<meta::BinaryRef>(Item.value_).id_==Kind) {
                            explain(this,"tag-write-cover-side");
                            return;
                        }
                    }
                    Art.append(New);
                } else Art[Index]=New;
            }
            if (!ValidValues("tag.artwork",Art)) { explain(this,"tag-write-picture"); return; }
            Changes[I]=Art;
        }
        for (auto It=Changes.cbegin();It!=Changes.cend();++It) {
            if (!Remove) model_->Row(It.key()).images_.insert(Hash,Bytes);
            model_->Apply({It.key()},{{"tag.artwork",It.value()}});
        }
        updateArtwork();
        emit selectionChanged();
    }
}

namespace hc::tag
{
    QJsonObject TagView::CaptureView() const
    {
        auto State=CaptureState();
        QJsonArray Selected;
        for (int I : selected_) if (I>=0 && I<model_->rowCount()) Selected.append(model_->Row(I).path_);
        State["selected"]=Selected;
        if (search_) State["filter"]=search_->text();
        if (kinds_) State["mediaKind"]=kinds_->checkedId();
        if (view_ && view_->getColumnCount() && view_->modelController()) {
            if (const auto* Scroll=view_->verticalScrollBar()) State["scroll"]=Scroll->value();
            State["marked"]=marked_>0;
            const int Current=cursor();
            if (Current>=0 && Current<model_->rowCount()) State["cursor"]=model_->Row(Current).path_;
        }
        return State;
    }

    void TagView::RestoreView(const QJsonObject& State)
    {
        RestoreState(State);
        if (!view_) return;
        if (kinds_ && State.contains("mediaKind")) {
            const int K=State["mediaKind"].toInt();
            if (auto* Button=kinds_->button(K)) { Button->setChecked(true); filter(K); }
        }
        if (search_) search_->setText(State["filter"].toString());
        QStringList Paths;
        for (const auto& Path : State["selected"].toArray()) Paths.append(Path.toString());
        if (!Paths.isEmpty()) Select(Paths);
        const auto Current=State["cursor"].toString();
        if (!State["marked"].toBool(true)) view_->deselectAll();
        for (int I=0;!Current.isEmpty() && I<proxy_->rowCount();++I) {
            const auto Index=proxy_->index(I,0);
            if (!selectable(Index) || model_->Row(Index.data(Qt::UserRole).toInt()).path_!=Current) continue;
            const auto Row=view_->getRow(Index);
            if (Row.isValid()) view_->setFocusedRowIndex(Row.rowIndex(),Qt::ControlModifier);
            break;
        }
        selection();
        view_->verticalScrollBar()->setValue(State["scroll"].toInt());
    }

    std::optional<workspace::Draft> TagView::CaptureDraft() const
    {
        if (pending_) return pending_;
        if (!Dirty()) return {};
        workspace::Draft Item;
        Item.key_.kind_="tag";
        Item.touched_=QDateTime::currentDateTimeUtc();
        QJsonArray Rows;
        for (int I=0;I<model_->rowCount();++I) {
            const auto& Row=model_->Row(I);
            if (!Row.Dirty() && (!active_ || active_->Valid() || !selected_.contains(I))) continue;
            if (Rows.isEmpty()) Item.title_=Row.name_;
            Rows.append(TagForm::CaptureRow(Row));
        }
        Item.body_["rows"]=Rows;
        if (active_) {
            Item.body_["input"]=active_->CaptureInput();
            QJsonArray Paths;
            for (int I : selected_) Paths.append(model_->Row(I).path_);
            Item.body_["selection"]=Paths;
        }
        return Item;
    }

    bool TagView::RestoreDraft(const workspace::Draft& Item)
    {
        if (Dirty() || !Park() || Item.key_.kind_!="tag" || Item.body_["rows"].toArray().isEmpty()) return false;
        pending_=Item;
        if (active_) active_->setEnabled(false);
        wasDirty_=true;
        updateButtons();
        checkDraft();
        return true;
    }

    void TagView::checkDraft()
    {
        if (!pending_) return;
        QHash<QString,int> ByPath;
        for (int I=0;I<model_->rowCount();++I) ByPath.insert(model_->Row(I).path_,I);
        QList<int> Need;
        const auto Rows=pending_->body_["rows"].toArray();
        for (const auto& Entry : Rows) {
            const int I=ByPath.value(Entry.toObject()["path"].toString(),-1);
            if (I>=0 && !model_->Row(I).missing_ && model_->Row(I).Media() && !model_->Row(I).detailed_) Need.append(I);
        }
        if (!Need.isEmpty()) { model_->Details(Need); return; }
        // 여러 파일을 한꺼번에 고친 경우 일부만 적용된 것처럼 보이지 않게 전부 확인한 뒤 넘긴다.
        QHash<int,TagRow> Restored;
        for (const auto& Entry : Rows) {
            const auto Object=Entry.toObject();
            const int I=ByPath.value(Object["path"].toString(),-1);
            if (I>=0) Restored.insert(I,model_->Row(I));
            if (I<0 || !TagForm::RestoreRow(Restored[I],Object)) {
                recovery_->Missing(tr("그사이 파일이 바뀌었거나 없어졌습니다"),Object["path"].toString(),
                    QString::fromUtf8(QJsonDocument(Rows).toJson()),[this]{
                        pending_.reset();
                        if (active_) active_->setEnabled(true);
                        recovery_->Clear();
                        updateButtons();
                    });
                return;
            }
        }
        auto Input=pending_->body_["input"].toObject();
        QSet<QString> Paths;
        for (const auto& Path : pending_->body_["selection"].toArray()) Paths.insert(Path.toString());
        QSet<QString> Selected;
        for (int I : selected_) Selected.insert(model_->Row(I).path_);
        if (Paths!=Selected) {
            // 확인을 기다리던 동안 사용자가 고른 다른 파일에 미완성 글을 붙이지 않는다.
            const auto Fields=Input["fields"].toObject();
            for (auto It=Fields.begin();It!=Fields.end();++It)
                if (It.value().toObject()["invalid"].toBool()) {
                    recovery_->Missing(tr("편집하던 파일의 선택이 바뀌었습니다"),tr("고치던 값은 복사하거나 버릴 수 있습니다."),
                        QString::fromUtf8(QJsonDocument(pending_->body_).toJson()),[this]{Revert();});
                    return;
                }
            Input={};
        }
        const auto Time=hc::ui::DraftNotice::Time(*pending_);
        for (auto It=Restored.begin();It!=Restored.end();++It) model_->Row(It.key())=std::move(It.value());
        for (auto It=Restored.begin();It!=Restored.end();++It) model_->Notify(It.key());
        refresh();
        if (active_) {
            active_->setEnabled(true);
            if (!Input.isEmpty()) active_->RestoreInput(Input);
        }
        pending_.reset();
        recovery_->Show(tr("저장하지 않은 변경을 되살렸습니다"),tr("%1에 고치던 태그입니다.").arg(Time));
        updateButtons();
    }

    void TagView::ShowExpired(const workspace::Draft& Item,int Days)
    {
        if (!pending_) recovery_->Expired(Item,Days);
    }

    void TagView::ShowUnreadable(int Count)
    {
        if (!pending_) recovery_->Unreadable(Count,[this]{recovery_->Clear(); emit removeUnreadableRequested();});
    }
}
