#include "stdafx.h"
#include "quickTagPopup.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "tagView.hpp"
#include "UniqueLibs/builtInFsModel.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/builtinTag.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include <QtConcurrent/QtConcurrentRun>
#include <QComboBox>
#include <QScrollArea>
#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommander/UIs/cmpPanel.hpp"
#include <fmwidgets/Button.h>
#include <fmwidgets/InputPopup.h>
#include <fmwidgets/Label.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/StylePaint.h>
#include <QScreen>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcQuickTagPopup, "hc.tag.quickTagPopup")

namespace hc::tag
{
    using namespace fm::ui;

    QuickTagPopup::QuickTagPopup(CmpPanel* Panel,CGridView* Grid,const QModelIndex& Cursor,const QStringList& Paths)
        : CalloutFrame(Grid),grid_(Grid),panel_(Panel),cursor_(Cursor),paths_(Paths)
    {
        setObjectName("quickTagPopup");
        setAttribute(Qt::WA_DeleteOnClose);
        InputPopup::install(this);
        auto* Root=new QVBoxLayout(contentWidget());
        Root->setContentsMargins(6,8,6,6);
        Root->setSpacing(3);
        auto* Header=new QHBoxLayout;
        auto* Art=new QLabel;
        Art->setFixedSize(64,64);
        Art->setAlignment(Qt::AlignCenter);
        Header->addWidget(Art);
        auto* Info=new QVBoxLayout;
        auto* Title=new Label(Paths.size()==1 ? QFileInfo(Paths.first()).fileName() : tr("파일 %1개").arg(Paths.size()),Label::SectionTitle);
        Title->setObjectName("tagQuickTitle");
        Title->setElideMode(Qt::ElideMiddle);
        Info->addWidget(Title);
        auto* Sub=new Label({},Label::Meta);
        Info->addWidget(Sub);
        Header->addLayout(Info,1);
        // 태그 상세와 같은 테두리 있는 24 × 24 닫기 단추
        auto* Close=new Button;
        Close->setGlyph(glyph::Close);
        Close->setCompact(true);
        Close->setFixedSize(24,24);
        Close->setToolTip(tr("닫기"));
        Close->setAccessibleName(tr("닫기"));
        connect(Close,&Button::clicked,this,&QWidget::close);
        Header->addWidget(Close,0,Qt::AlignTop);
        Root->addLayout(Header);
        view_=new TagView(Paths,Paths,this,true);
        Root->addWidget(view_,1);
        auto Type=MediaKind(Paths.first());
        for (const auto& Path : Paths) if (Type!=MediaKind(Path)) Type=Kind::All;
        QStringList Fields;
        switch (Type) {
        case Kind::Audio: Fields={"tag.title","tag.artist","tag.album","tag.track","tag.year","tag.genre","tag.rating"}; break;
        case Kind::Photo: Fields={"tag.photo.taken","tag.title","tag.comment","tag.keywords","tag.rating","tag.copyright","tag.photo.gps"}; break;
        case Kind::Video: Fields={"tag.title","tag.year","tag.genre","tag.comment","tag.video.season","tag.video.episode"}; break;
        default: Fields=FormKeys(Type,false); break;
        }
        const auto Quick=settings::AppSettings().Read(settings::Section::General).toObject()["tags"].toObject()["quick"].toObject();
        const auto Custom=Quick[Type==Kind::Audio ? "audio" : Type==Kind::Photo ? "photo" : Type==Kind::Video ? "video" : ""].toArray();
        QStringList Keys;
        const auto Allowed=FormKeys(Type,true);
        for (const auto Item : Custom) if (Allowed.contains(Item.toString())) Keys.append(Item.toString());
        if (!Keys.isEmpty()) Fields=Keys;
        setProperty("enterNext",Quick["enter"].toInt()==1);
        setProperty("saveOnLeave",Quick["leave"].toInt()==1);
        view_->Form()->SetQuickFields(Fields);
        view_->Form()->Bind(view_->Selected(),true);
        const auto Glyph=Type==Kind::Photo ? fm::style::Glyph::Image :
            Type==Kind::Video ? fm::style::Glyph::Video : fm::style::Glyph::Audio;
        const auto Placeholder=fm::style::glyphIcon(Glyph,palette().color(QPalette::Text),36).pixmap(36,36);
        Art->setPixmap(Placeholder);
        if (auto* Genres=view_->Form()->findChild<QComboBox*>("tagQuickGenres")) {
            auto* Watch=new QFutureWatcher<QStringList>(Genres);
            connect(Watch,&QFutureWatcherBase::finished,Genres,[Genres,Watch] {
                const QSignalBlocker Guard(Genres);
                const auto Before=Genres->currentText();
                for (const auto& Text : Watch->result()) if (Genres->findText(Text)<0) Genres->addItem(Text);
                if (Genres->currentText()!=Before) Genres->setEditText(Before);
                Watch->deleteLater();
            });
            const auto Config=settings::Paths().directory_;
            const auto Folder=QFileInfo(Paths.first()).absolutePath();
            Watch->setFuture(QtConcurrent::run([Config,Folder] {
                QStringList Values;
                const auto Package=BuiltinTagOptions();
                if (Package) {
                    meta::SqliteMetaStore Db(QDir(Config).filePath("meta/meta.db"),QString::fromStdString(Package->approval_.reviewed_.sha256_));
                    Db.ScanFolder(Folder,{"tag.genre"},{},[&](const meta::ReadResult& R) {
                        for (const auto& Name : Strings(R.fields_.value("tag.genre")))
                            if (Values.size()<128 && !Values.contains(Name)) Values.append(Name);
                    });
                }
                return Values;
            }));
        }
        auto* Layout=qobject_cast<QVBoxLayout*>(view_->Form()->layout());
        auto* Hint=new Label(property("enterNext").toBool() ?
            tr("Enter 저장 후 다음 · Ctrl+Shift+Enter 저장 후 이전") :
            tr("Enter 저장 · Ctrl+Enter 저장 후 다음 · Ctrl+Shift+Enter 저장 후 이전 · Esc 닫기"),Label::Meta);
        Hint->setWordWrap(true);
        Layout->insertWidget(1,Hint);
        if (Type==Kind::Photo)
            Layout->insertWidget(1,new Label(tr("촬영 일시는 확인을 거쳐 변경합니다."),Label::Meta));
        auto* Row=qobject_cast<QHBoxLayout*>(Layout->itemAt(Layout->count()-1)->layout());
        auto* Open=new Button(tr("편집기에서"));
        Open->setCompact(true);
        Open->setFont(fm::style::pixelFont(font(),12.5));
        int Count=0,Ordinal=0;
        if (Paths.size()==1 && Cursor.isValid()) {
            const auto* Model=Grid->BaseModel();
            for (int I=0;I<Cursor.model()->rowCount();++I) {
                auto At=Cursor.sibling(I,0);
                while (auto* Proxy=qobject_cast<const QAbstractProxyModel*>(At.model())) At=Proxy->mapToSource(At);
                if (At.model()!=Model) continue;
                const auto Entry=Grid->BaseModel()->GetFileInfo(At);
                if (!Entry || Entry->Name_==".." || !Entry->storageEntry_ || Entry->storageEntry_->directory_) continue;
                ++Count;
                if (Cursor.row()==I) Ordinal=Count;
            }
        }
        Row->insertWidget(0,new Label(Ordinal ? tr("%1 / %2 번째 파일").arg(Ordinal).arg(Count) :
            tr("%1개 선택").arg(Paths.size()),Label::Meta));
        Row->insertWidget(Row->count()-1,Open);
        connect(Open,&Button::clicked,this,[this] {
            if (close() && panel_) if (auto* Editor=panel_->ShowTagView()) Editor->Select(paths_);
        });
        connect(view_,&TagView::finished,this,&QWidget::close);
        connect(view_->Form(),&TagForm::save,this,[this]{advance(0);});
        connect(view_,&TagView::selectionChanged,this,[this,Sub,Art,Placeholder] {
            if (view_->Selected().isEmpty()) return;
            const auto& R=view_->Model()->Row(view_->Selected().front());
            Sub->setText(R.Technical());
            if (auto* Cover=view_->findChild<Button*>("tagCover"))
                Art->setPixmap(Cover->icon().isNull() ? Placeholder : Cover->icon().pixmap(64,64));
            if (!qobject_cast<QLineEdit*>(focusWidget())) view_->Form()->FocusFirst();
        });
        auto Anchor=Grid->MenuAnchor(Cursor);
        auto* Screen=QGuiApplication::screenAt(Anchor);
        const auto Area=(Screen ? Screen : Grid->screen())->availableGeometry().adjusted(4,4,-4,-4);
        auto* Scroll=view_->Form()->findChild<QScrollArea*>();
        const int Body=Scroll->widget()->layout()->sizeHint().height();
        Scroll->setFixedHeight(qMin(Body,qMax(100,Area.height()-210)));
        const int W=qMin(450,Area.width());
        resize(W,qMin(Area.height(),qMax(sizeHint().height(),layout()->totalHeightForWidth(W))));
        const bool Right=Anchor.x()+width()>Area.right();
        setArrowSide(Right ? CalloutFrame::Right : CalloutFrame::Left);
        const int Top=qBound(Area.top(),Anchor.y()-44,qMax(Area.top(),Area.bottom()-height()));
        setArrowOffset(Anchor.y()-Top);
        move(qBound(Area.left(),Anchor.x()-(Right ? width() : 0),qMax(Area.left(),Area.right()-width())),Top);
    }

    void QuickTagPopup::closeEvent(QCloseEvent* Event)
    {
        if (prompting_) { Event->ignore(); return; }
        QScopedValueRollback Guard(prompting_,true);
        // A modal question closes the active Qt popup. Release its grab before
        // entering that event loop and restore the same draft on cancellation.
        if (view_->Dirty()) hide();
        if (!(property("saveOnLeave").toBool() ? view_->Save() : view_->RequestClose())) {
            Event->ignore();
            QTimer::singleShot(0,this,[this]{show(); view_->EnsureKeyboardFocusOnView();});
            return;
        }
        view_->CloseView();
        Event->accept();
        if (grid_) QTimer::singleShot(0,grid_,[Grid=grid_] {
            if (Grid && Grid->isVisible() && !QApplication::activePopupWidget()) Grid->EnsureKeyboardFocusOnView();
        });
    }

    void QuickTagPopup::advance(int Step)
    {
        hide();
        if (!view_->Save()) { show(); view_->EnsureKeyboardFocusOnView(); return; }
        if (Step && grid_ && cursor_.isValid() && paths_.size()==1) {
            for (int I=cursor_.row()+Step;I>=0 && I<cursor_.model()->rowCount();I+=Step) {
                const auto Next=cursor_.sibling(I,0);
                auto Paths=grid_->ShellMenuPaths(Next,false);
                if (Paths.size()!=1 || MediaKind(Paths.front())==Kind::Other || !QFileInfo(Paths.front()).isFile()) continue;
                if (close() && panel_ && grid_) (new QuickTagPopup(panel_,grid_,Next,Paths))->show();
                return;
            }
        }
        close();
    }

    void QuickTagPopup::keyPressEvent(QKeyEvent* Event)
    {
        if (Event->key()==Qt::Key_Escape) { close(); return; }
        if (Event->key()==Qt::Key_Return || Event->key()==Qt::Key_Enter) {
            advance(Event->modifiers()&Qt::ControlModifier ? (Event->modifiers()&Qt::ShiftModifier ? -1 : 1) : int(property("enterNext").toBool()));
            return;
        }
        CalloutFrame::keyPressEvent(Event);
    }
}
