#include "stdafx.h"
#include "tagView.hpp"
#include "tagTransformDialog.hpp"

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
                if (kind_!=Kind::All && Item.kind_!=kind_) return false;
                if (text_.isEmpty() || Item.name_.contains(text_,Qt::CaseInsensitive)) return true;
                for (int I=1;I<sourceModel()->columnCount();++I)
                    if (sourceModel()->index(Row,I).data().toString().contains(text_,Qt::CaseInsensitive)) return true;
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
            QMessageBox::warning(Parent,QObject::tr("태그 저장"),Error.description_+" "+Error.recovery_+"\n"+Code);
        }
    }

    bool TagView::Enabled() { return meta::TagsEnabled(settingsObject()); }

    TagView::TagView(const QStringList& Paths,const QStringList& Selected,QWidget* Parent,bool Quick)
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
        model_->Load(Paths,meta::Service::Shared(settings::Paths().directory_,settingsObject()));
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
            view_->tableOptions().setColumnAutoWidth(false);
            view_->setFileManagerMode(true);
            useFileRowFocus(view_);
            icons::FileIconService::Instance().Subscribe(proxy_,[this]{
                if (!closing_ && proxy_->rowCount()) emit proxy_->dataChanged(proxy_->index(0,0),proxy_->index(proxy_->rowCount()-1,0),{Qt::DecorationRole});
            });
            widths_.setSingleShot(true);
            connect(&widths_,&QTimer::timeout,this,&TagView::fitColumns);
            connect(model_,&QAbstractItemModel::dataChanged,this,[this](const QModelIndex& Start) {
                if (Start.row()<64 && !widths_.isActive()) widths_.start(120);
            });
            for (int I=0;I<model_->columnCount();++I) {
                auto* C=static_cast<Qtitan::GridTableColumn*>(view_->addColumn(I,model_->headerData(I,Qt::Horizontal).toString()));
                C->setAutoWidth(false);
                C->setMinWidth(36);
                if (model_->Keys()[I]=="tag.rating") {
                    C->setEditorType(Qtitan::GridEditor::DelegateAdapter);
                    auto* Repository=static_cast<Qtitan::GridDelegateAdapterEditorRepository*>(C->editorRepository());
                    Repository->setDelegate(new RatingDelegate(Repository));
                }
                C->setTextAlignment(Qt::AlignLeft|Qt::AlignVCenter);
                C->dataBinding()->setSortRole(Qt::ItemDataRole(TagGridModel::SortRole));
            }
            for (auto* Action : view_->actions()) { Action->disconnect(); Action->setShortcut({}); }
            connect(view_,&Qtitan::GridViewBase::sortingChanged,this,[this] {
                for (int I=0;I<model_->columnCount();++I) {
                    auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
                    if (C && C->sortOrder()!=Qtitan::SortNone) {
                        model_->Order(I,C->sortOrder()==Qtitan::SortDescending);
                        break;
                    }
                }
            },Qt::QueuedConnection);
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
        Root->addWidget(Splitter,1);
        if (!quick_) {
            Splitter->setStretchFactor(0,1);
            Splitter->setSizes({390,205}); // Reserve space for the second line of the artwork caption.
        }
        connect(model_,&TagGridModel::changed,this,&TagView::updateButtons);
        connect(model_,&TagGridModel::loaded,this,[this](int I) {
            if (selected_.contains(I)) refresh();
        });
        connect(qApp,&QApplication::focusChanged,this,[this](QWidget*,QWidget* Now) {
            if (Now && isAncestorOf(Now)) emit sig_NotifyViewActivated();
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
        Bar->setContentsMargins(5,3,5,3);
        Bar->setSpacing(2);
        auto Add=[&](const QString& Text,glyph::Glyph Icon,auto Action) {
            auto* B=new Button(Text);
            B->setCompact(true);
            B->setRole(Button::Subtle);
            B->setGlyph(Icon);
            BindScreenFont(B,12);
            buttons_.append(B);
            Bar->addWidget(B);
            connect(B,&Button::clicked,this,Action);
        };
        Add(tr("저장"),glyph::Save,[this]{Save();});
        Add(tr("되돌리기"),glyph::Undo,&TagView::Revert);
        Add(tr("파일 이름 → 태그"),glyph::Convert,[this]{emit transformRequested(0);});
        Add(tr("태그 → 이름"),glyph::Convert,[this]{emit transformRequested(1);});
        const bool Video=model_->Count(Kind::Video)>0 && !model_->Count(Kind::Audio);
        if (!Video) Add(tr("자동 번호"),glyph::Numbering,[this]{emit transformRequested(2);});
        Add(Video ? tr("작품 정보") : tr("매칭"),glyph::Network,[this] {
            if (!detail_) emit detailRequested(true);
            QTimer::singleShot(0,this,[this]{emit lookupRequested();});
        });
        buttons_.last()->setObjectName("tagLookupAction");
        connect(this,&TagView::transformRequested,this,[this](int Action) {
            if (active_ && active_->Valid() && !saving_) TagTransformDialog::Run(this,Action);
        });
        Bar->addStretch();
        const QStringList Categories{tr("전체"),tr("오디오"),tr("사진"),tr("동영상")};
        const glyph::Glyph Icons[]={glyph::None,glyph::Audio,glyph::Image,glyph::Video};
        auto* Group=new QButtonGroup(this);
        int Kinds=0;
        for (int K=1;K<=3;++K) Kinds+=model_->Count(Kind(K))>0;
        for (int K=Kinds>1 ? 0 : 1;K<=3;++K) {
            const auto Count=model_->Count(Kind(K));
            if (!Count) continue;
            auto* B=new ChipButton(Categories[K]+" "+QString::number(Count));
            B->setGlyph(Icons[K]);
            B->setFilterStyle(true);
            BindScreenFont(B,12);
            B->setCheckable(true);
            B->setChecked(K==0 || Kinds==1);
            Group->addButton(B,K);
            buttons_.append(B);
            Bar->addWidget(B);
        }
        connect(Group,&QButtonGroup::idClicked,this,&TagView::filter);
        search_=new QLineEdit;
        search_->setObjectName("tagFilter");
        search_->setClearButtonEnabled(true);
        search_->setPlaceholderText(tr("필터"));
        BindScreenFont(search_,12.5,QFont::Normal,26);
        search_->setFixedWidth(128);
        connect(search_,&QLineEdit::textChanged,this,[this](const QString& Text) {
            static_cast<KindFilter*>(proxy_)->Search(Text);
            Select({});
        });
        Bar->addWidget(search_);
        overflow_=new QToolButton;
        overflow_->setObjectName("tagMore");
        overflow_->setIcon(fm::style::glyphIcon(fm::style::Glyph::More,palette().color(QPalette::Text),16));
        overflow_->setPopupMode(QToolButton::InstantPopup);
        auto* Menu=new fm::ui::Menu(overflow_);
        overflow_->setMenu(Menu);
        connect(Menu,&QMenu::aboutToShow,this,[this,Menu] {
            Menu->clear();
            for (auto* B : buttons_) if (B->isHidden()) {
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
                    view_->clearGrouping();
                    if (On) {
                        auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(int(Album)));
                        C->setGroupIndex(0);
                        view_->expandAll();
                    }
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

    void TagView::fitToolbar()
    {
        if (!strip_) return;
        int Available=width()-layout_->sizeHint().width()-overflow_->sizeHint().width()-22;
        auto* Lookup=strip_->findChild<QAbstractButton*>("tagLookupAction");
        const bool Video=model_->Count(Kind::Video)>0 && !model_->Count(Kind::Audio);
        if (Video && Lookup) Available-=Lookup->sizeHint().width()+2;
        const bool Show=Available>=search_->width()+buttons_[0]->sizeHint().width()+buttons_[1]->sizeHint().width()+10;
        search_->setVisible(Show);
        if (Show) Available-=search_->width()+2;
        // Keep the active kind next to the filter before spending space on transformations.
        const auto Fit=[&](QAbstractButton* B) {
            const int Width=B->sizeHint().width()+2;
            B->setVisible(Available>=Width);
            if (Available>=Width) Available-=Width;
        };
        if (Video && Lookup) Lookup->show();
        Fit(buttons_[0]);
        Fit(buttons_[1]);
        for (auto* B : buttons_) if (B->isCheckable() && B->isChecked()) Fit(B);
        for (auto* B : buttons_) if (B->isCheckable() && !B->isChecked()) Fit(B);
        for (int I=2;I<buttons_.size();++I) if (!buttons_[I]->isCheckable() && (!Video || buttons_[I]!=Lookup)) Fit(buttons_[I]);
    }

    void TagView::fitColumns()
    {
        if (!view_ || closing_) return;
        const QFontMetrics Header(view_->options().columnFont());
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
            C->setWidth(Width);
            defaults_[Key]=C->width();
        }
        view_->endUpdate();
    }

    void TagView::resizeEvent(QResizeEvent* Event)
    {
        CViewT::resizeEvent(Event);
        fitToolbar();
    }

    void TagView::filter(int K)
    {
        fitToolbar();
        view_->deselectAll();
        static_cast<KindFilter*>(proxy_)->Set(Kind(K));
        Select({});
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
            if (!Pick.contains(model_->Row(At.data(Qt::UserRole).toInt()).path_)) continue;
            const auto R=view_->getRow(At);
            if (!R.isValid()) continue;
            if (Focus<0) Focus=R.rowIndex();
            view_->selectRow(R.rowIndex(),Qtitan::Select);
        }
        view_->endUpdate();
        if (proxy_->rowCount()) view_->setFocusedRowIndex(qMax(0,Focus),Qt::ControlModifier);
        selection();
    }

    void TagView::selection()
    {
        if (closing_ || !view_) return;
        QList<int> Rows;
        if (view_->selection())
            for (const auto& Index : view_->selection()->selectedRowIndexes())
                if (Index.isValid()) Rows.append(Index.data(Qt::UserRole).toInt());
        if (Rows.isEmpty() && view_->focusedRow().isValid()) {
            const auto Index=view_->focusedRow().modelIndex(0);
            if (Index.isValid()) Rows.append(Index.data(Qt::UserRole).toInt());
        }
        if (Rows==selected_ && generation_) return;
        selected_=Rows;
        refresh();
    }

    void TagView::BindForm(TagForm* Form)
    {
        if (active_ && active_!=Form) disconnect(active_,nullptr,this,nullptr);
        active_=Form;
        if (!quick_) connect(Form,&TagForm::save,this,[this]{Save();});
        connect(Form,&TagForm::revert,this,[this]{if (quick_) emit finished(); else Revert();});
        connect(Form,&TagForm::artMenu,this,&TagView::ArtworkMenu);
        connect(Form,&TagForm::extract,this,[this]{ExtractArt();});
        connect(Form,&TagForm::replaceCover,this,[this]{
            if (selected_.isEmpty()) return;
            const auto Art=model_->Row(selected_.first()).Value("tag.artwork");
            if (!Art.isEmpty()) changeArt(0,false,std::get<meta::BinaryRef>(Art.first().value_).id_);
        });
        connect(Form,&TagForm::edited,this,&TagView::updateButtons);
        Form->Bind(selected_,true);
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

    bool TagView::Dirty() const { return model_->Dirty() || (active_ && !active_->Valid()); }
    QString TagView::Status() const { return model_->Status(int(selected_.size())); }
    void TagView::updateButtons()
    {
        if (active_) active_->SetDirty(model_->Dirty());
        if (buttons_.size()>=2) {
            buttons_[0]->setEnabled(!saving_ && model_->Dirty() && active_ && active_->Valid());
            buttons_[1]->setEnabled(!saving_ && Dirty());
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

    QJsonObject TagView::CaptureState() const
    {
        QJsonObject Columns,Custom;
        if (view_) for (int I=0;I<model_->columnCount();++I) {
            const auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I));
            const auto Key=model_->Keys()[I];
            if (C) {
                Columns[Key]=C->width();
                if (resized_.contains(Key) || C->width()!=defaults_.value(Key)) Custom[Key]=C->width();
            }
        }
        return {{"kind","tag"},{"layout",detail_ ? "two" : "one"},{"columns",Columns},{"customWidths",Custom},{"columnSet",model_->Keys().join("|")}};
    }

    void TagView::RestoreState(const QJsonObject& State)
    {
        if (!view_) return;
        const auto Widths=State["columnSet"].toString(model_->Keys().join("|"))==model_->Keys().join("|") ?
            State["customWidths"].toObject(State["columns"].toObject()) : QJsonObject{};
        for (int I=0;I<model_->columnCount();++I) {
            const auto W=Widths[model_->Keys()[I]].toInt();
            if (W>=24 && W<=4096) {
                resized_.insert(model_->Keys()[I]);
                static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I))->setWidth(W);
            }
        }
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
        if (Event->type()==QEvent::ShortcutOverride || Event->type()==QEvent::KeyPress) {
            const auto* K=static_cast<QKeyEvent*>(Event);
            if (K->key()==Qt::Key_F5 || K->key()==Qt::Key_F6 || K->key()==Qt::Key_F8) {
                Event->accept();
                return true;
            }
        }
        return CViewT::eventFilter(Watched,Event);
    }

    bool TagView::RequestClose()
    {
        if (saving_) return false;
        if (!Dirty()) return true;
        const auto Answer=QMessageBox::question(this,tr("태그 편집"),tr("저장하지 않은 변경이 있습니다. 저장하시겠습니까?"),
            QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Cancel);
        if (Answer==QMessageBox::Discard) { Revert(); return true; }
        return Answer==QMessageBox::Save && Save();
    }

    void TagView::Revert()
    {
        model_->Revert();
        refresh();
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
            Options.rangeApproved_=QMessageBox::question(this,tr("제자리 쓰기"),
                tr("%1 · 패딩 안에서 쓸 수 있으면 변경 범위를 먼저 백업하고 제자리에 쓰시겠습니까?").arg(Row.name_),
                QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)==QMessageBox::Yes;
            if (!Options.rangeApproved_) return false;
        }
        if (Row.extension_=="mp3" && (Edit["id3"].toInt() || Edit["removeApe"].toBool())) {
            Options.id3_=meta::SafeTagWriter::CompareId3(Row.original_.key_,Edit["id3"].toInt(),Edit["removeApe"].toBool());
            if (!Options.id3_) { explain(this,"tag-write-id3"); return false; }
            if (QMessageBox::question(this,tr("MP3 태그 변환 확인"),Row.name_+"\n"+Options.id3_->details_.join('\n'),
                    QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return false;
            Options.id3_->versionApproved_=Options.id3_->apeApproved_=true;
        }
        auto Jobs=FileJobService::Acquire(FileJobService::Events(),true,true,2);
        auto Task=meta::SafeTagWriter::Submit(*Jobs,Row.Changes(),std::move(Options));
        if (!Task.HasValue()) { explain(this,QString::fromStdString(Task.Failure().code_)); return false; }
        auto& Future=Task.Value().completion_;
        QProgressDialog Progress(tr("%1 태그를 저장하고 있습니다.").arg(Row.name_),{},0,0,this);
        Progress.setWindowModality(Qt::ApplicationModal);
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
        model_->Reload(I);
        return true;
    }

    bool TagView::Save()
    {
        if (saving_ || !active_ || !active_->Valid()) return false;
        if (!model_->Dirty()) return true;
        const auto Refresh=qScopeGuard([this]{updateButtons();});
        QScopedValueRollback Guard(saving_,true);
        if (!quick_ && !TagTransformDialog::Confirm(this)) return false;
        meta::WriteOptions Options;
        Options.run_=QUuid::createUuid().toString(QUuid::Id128);
        Options.config_=settings::Paths().directory_;
        Options.libraries_=QCoreApplication::applicationDirPath()+"/Libs";
        for (int I=0;I<model_->rowCount();++I) {
            if (model_->Row(I).pending_.contains("tag.photo.taken") ||
                model_->Row(I).pending_.contains(RawId({"exif","Photo","DateTimeOriginal"}))) {
                if (settingsObject()["edit"].toObject()["taken"].toInt()==1) {
                    QMessageBox::warning(this,tr("촬영 일시 변경"),tr("태그 관리 설정에서 촬영 일시 변경을 허용해 주세요."));
                    return false;
                }
                if (QMessageBox::question(this,tr("촬영 일시 변경"),tr("선택한 사진의 촬영 일시를 변경하시겠습니까?"),
                    QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return false;
                break;
            }
        }
        for (int I=0;I<model_->rowCount();++I) {
            if (model_->Row(I).pending_.isEmpty()) continue;
            Options.sequence_=I;
            if (!saveRow(I,Options)) return false;
        }
        refresh();
        return true;
    }

    void TagView::loadArtwork()
    {
        if (!active_) return;
        active_->DisplayArt({},tr("아트워크"),false);
        if (selected_.isEmpty()) return;
        QList<Pictures> Pending;
        for (int I : selected_) {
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
        if (!active_ || selected_.isEmpty()) return;
        const auto& First=model_->Row(selected_.first());
        const auto Art=First.Value("tag.artwork");
        for (int I : selected_) {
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
        auto Info=(Ref.id_.contains("back",Qt::CaseInsensitive) ? tr("뒤표지") : tr("앞표지"))+
            tr(" · %1×%2").arg(Size.width()).arg(Size.height());
        if (selected_.size()>1) Info+=tr("\n%1개 파일 같음").arg(selected_.size());
        active_->DisplayArt(Image,Info,true);
    }

    void TagView::ExtractArt(int Index)
    {
        if (selected_.isEmpty()) return;
        const auto& R=model_->Row(selected_.first());
        const auto Items=R.Value("tag.artwork");
        if (Index<0 || Index>=Items.size()) return;
        const auto Ref=std::get<meta::BinaryRef>(Items[Index].value_);
        const auto Bytes=R.images_.value(Ref.sha256_);
        if (Bytes.isEmpty()) return;
        const auto Output=QFileDialog::getSaveFileName(this,tr("표지 추출"),Ref.mime_=="image/png" ? "cover.png" : "cover.jpg");
        if (Output.isEmpty()) return;
        for (int I=0;I<model_->rowCount();++I) if (QFileInfo(Output)==QFileInfo(model_->Row(I).path_)) {
            QMessageBox::warning(this,tr("표지 추출"),tr("원본과 다른 파일 이름을 선택하세요."));
            return;
        }
        QSaveFile File(Output);
        if (!File.open(QIODevice::WriteOnly) || File.write(Bytes)!=Bytes.size() || !File.commit())
            QMessageBox::warning(this,tr("표지 추출"),File.errorString());
    }

    void TagView::ArtworkMenu()
    {
        if (selected_.isEmpty()) return;
        fm::ui::Menu Menu(this);
        const auto& First=model_->Row(selected_.first());
        const auto Art=First.Value("tag.artwork");
        Menu.addAction(tr("앞표지 추가…"),this,[this]{changeArt(-1,false,"Front Cover");});
        if (!QStringList{"m4a","m4v","mp4","mov","mkv"}.contains(First.extension_))
            Menu.addAction(tr("뒤표지 추가…"),this,[this]{changeArt(-1,false,"Back Cover");});
        for (int I=0;I<Art.size();++I) {
            const auto Kind=std::get<meta::BinaryRef>(Art[I].value_).id_;
            Menu.addSeparator();
            Menu.addAction(tr("%1번 바꾸기…").arg(I+1),this,[this,I,Kind]{changeArt(I,false,Kind);});
            Menu.addAction(tr("%1번 삭제").arg(I+1),this,[this,I,Kind]{changeArt(I,true,Kind);});
            Menu.addAction(tr("%1번 추출…").arg(I+1),this,[this,I]{ExtractArt(I);});
        }
        Menu.exec(QCursor::pos());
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
        for (int I : selected_) {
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
