#include "stdafx.h"
#include "lyricsPage.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "tagLookupDialog.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/areaFontBinding.hpp"
#include <fmwidgets/SegmentedControl.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/ProgressBar.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <QHeaderView>
#include <QPlainTextEdit>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QSyntaxHighlighter>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcLyricsPage, "hc.tag.lyricsPage")

namespace hc::tag
{
    using namespace fm::ui;
    using namespace online;

    namespace {
        QString difference(const Lyrics& L)
        {
            if (!L.difference_) return "—";
            const auto Ms=*L.difference_;
            return (Ms>0 ? "+" : QString())+QString::number(Ms/1000.0,'g',4)+QObject::tr("초");
        }

        QString kind(const Lyrics& L,bool Single)
        {
            if (L.instrumental_) return QObject::tr("연주곡");
            if (!L.synced_.isEmpty()) return QObject::tr("싱크");
            return Single ? QObject::tr("일반") : QObject::tr("일반만");
        }

        QSize badgeSize(const QString& Text,fm::style::Tone Tone)
        {
            // At fractional native scale, the painter can round each glyph up
            // while tagSize measures the whole run with fractional advances.
            return fm::style::tagSize(Text,Tone,true,false)+QSize(int(Text.size()),0);
        }

        class ResultDelegate final : public QStyledItemDelegate
        {
        public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint(QPainter* Painter,const QStyleOptionViewItem& Option,const QModelIndex& Index) const override
            {
                if (Index.data(Qt::UserRole+2).toBool()) {
                    Painter->save();
                    Painter->setOpacity(.55);
                    QStyledItemDelegate::paint(Painter,Option,Index);
                    Painter->restore();
                    return;
                }
                if (!Index.data(Qt::UserRole).isValid()) return QStyledItemDelegate::paint(Painter,Option,Index);
                const auto Text=Index.data().toString();
                const auto Tone=fm::style::Tone(Index.data(Qt::UserRole).toInt());
                const auto Box=QStyle::alignedRect(Qt::LeftToRight,Qt::AlignCenter,
                    badgeSize(Text,Tone),Option.rect);
                Painter->save();
                Painter->setRenderHint(QPainter::Antialiasing);
                const auto& Colors=fm::style::themeColorsFor(Option.widget);
                fm::style::paintTag(Painter,Box,Text,Tone,Colors,true);
                if (Index.data(Qt::UserRole+1).toBool()) {
                    Painter->setPen(QPen(Colors[fm::style::Token::Fg3],1,Qt::DashLine));
                    Painter->setBrush(Qt::NoBrush);
                    const int Radius=fm::style::squareCorners(Colors) ? 0 : 10;
                    Painter->drawRoundedRect(QRectF(Box).adjusted(.5,.5,-.5,-.5),Radius,Radius);
                }
                Painter->restore();
            }
        };

        class Timestamps final : public QSyntaxHighlighter
        {
        public:
            explicit Timestamps(QPlainTextEdit* Preview) : QSyntaxHighlighter(Preview->document()),preview_(Preview) {}
        private:
            void highlightBlock(const QString& Text) override
            {
                if (!Text.startsWith('[')) return;
                const int End=int(Text.indexOf(']'));
                if (End>0) setFormat(0,End+1,fm::style::themeColorsFor(preview_)[fm::style::Token::AccentFg]);
            }
            QPlainTextEdit* preview_;
        };

        void badge(QTableWidgetItem* Item,const Lyrics& L,bool Existing=false,bool Missing=false)
        {
            using fm::style::Tone;
            const auto Kind=Existing ? Tone::Ok : Missing ? Tone::Warn : L.synced_.isEmpty() ? Tone::Mute : Tone::Info;
            Item->setData(Qt::UserRole,int(Kind));
            Item->setData(Qt::UserRole+1,L.instrumental_);
        }
    }

    LyricsPage::LyricsPage(TagView* View,QWidget* Parent)
        : QWidget(Parent),view_(View),client_(LookupClient::Shared(settings::Paths().directory_))
    {
        setObjectName("lyricsPage");
        targets_=new LookupTargets(this);
        auto* Layout=new QVBoxLayout(targets_->content_);
        Layout->setContentsMargins(8,6,8,4);
        auto* Header=new QHBoxLayout;
        auto* Find=new Button(tr("LRCLIB 에서 찾기"));
        find_=Find;
        Find->setRole(Button::Primary);
        Find->setCompact(true);
        Find->setObjectName("lyricsFind");
        Header->addWidget(Find);
        status_=new Label({},Label::Summary);
        status_->setObjectName("lyricsStatus");
        Header->addWidget(status_);
        auto* File=new Label({},Label::Minor);
        File->setElideMode(Qt::ElideMiddle);
        File->setTextFormat(Qt::PlainText);
        File->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
        file_=File;
        Header->addWidget(File,1);
        Layout->addLayout(Header);
        auto* Bar=new ProgressBar;
        Bar->setThickness(ProgressBar::ThinBar);
        progress_=Bar;
        Layout->addWidget(Bar);
        table_=new QTableWidget;
        table_->setObjectName("lyricsTable");
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setSelectionMode(QAbstractItemView::SingleSelection);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->verticalHeader()->hide();
        table_->verticalHeader()->setMinimumSectionSize(22);
        table_->verticalHeader()->setDefaultSectionSize(26);
        table_->setWordWrap(false);
        table_->setShowGrid(false);
        table_->setItemDelegate(new ResultDelegate(table_));
        table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        theme::BindCodeFont(table_);
        Layout->addWidget(table_,3);
        preview_=new QPlainTextEdit;
        preview_->setReadOnly(true);
        preview_->setObjectName("lyricsPreview");
        theme::BindCodeFont(preview_);
        auto* Times=new Timestamps(preview_);
        connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,Times,&Timestamps::rehighlight);
        Layout->addWidget(preview_,2);
        auto* Actions=new QHBoxLayout;
        Actions->addWidget(new Label(tr("넣을 곳"),Label::Meta));
        destination_=new SegmentedControl({tr("가사 필드 + .lrc"),tr("가사 필드만"),tr(".lrc 만")});
        destination_->setObjectName("lyricsDestination");
        destination_->setSegmentSize(SegmentedControl::Compact);
        destination_->setCurrentIndex(0);
        Actions->addWidget(destination_);
        Actions->addStretch();
        auto* Retry=new Button(tr("없음만 다시 찾기"));
        retry_=Retry;
        Retry->setObjectName("lyricsRetry");
        Retry->setCompact(true);
        Actions->addWidget(Retry);
        auto* Apply=new Button(tr("적용"));
        apply_=Apply;
        Apply->setObjectName("lyricsApply");
        Apply->setRole(Button::Primary);
        Apply->setCompact(true);
        Actions->addWidget(Apply);
        Layout->addLayout(Actions);
        hint_=new Label({},Label::Help);
        hint_->setTextFormat(Qt::PlainText);
        Layout->addWidget(hint_);
        existing_=new Label({},Label::Caption);
        existing_->setObjectName("lyricsExisting");
        Layout->addWidget(existing_);
        current_=new QPlainTextEdit;
        current_->setObjectName("lyricsCurrent");
        current_->setReadOnly(true);
        Layout->addWidget(current_,1);
        connect(client_,&LookupClient::requestDelay,this,[this](QObject* Owner,int Delay) {
            if (Owner!=this || songs_.size()<2) return;
            file_->setText(Delay>0 ? tr("다음 요청 %1초 뒤").arg((Delay+99)/100/10.0,0,'f',1) : QString());
        });
        connect(Find,&Button::clicked,this,[this]{if (running_) stop(); else search(false);});
        connect(Retry,&Button::clicked,this,[this]{search(true);});
        connect(Apply,&Button::clicked,this,&LyricsPage::apply);
        connect(destination_,&SegmentedControl::currentIndexChanged,this,[this] {
            if (songs_.size()>1) for (int I=0;I<songs_.size();++I) render(I);
            updateActions();
        });
        connect(table_,&QTableWidget::currentCellChanged,this,[this](int Row) {
            if (songs_.size()==1) {
                const auto L=candidates_.value(Row);
                preview_->setPlainText(L.synced_.isEmpty() ? L.plain_ : L.synced_);
            }
            current();
            updateActions();
        });
        connect(table_,&QTableWidget::itemChanged,this,[this](QTableWidgetItem* Item) {
            if (songs_.size()>1 && Item->column()==3) {
                songs_[Item->row()].checked_=Item->checkState()==Qt::Checked;
                updateActions();
            }
        });
        connect(View->Model(),&QAbstractItemModel::modelAboutToBeReset,this,&LyricsPage::reset);
        connect(View,&TagView::closed,this,&LyricsPage::reset);
        connect(View,&QObject::destroyed,this,&LyricsPage::reset);
    }

    void LyricsPage::reset()
    {
        client_->CancelAll(this);
        queue_.clear();
        positions_.clear();
        songs_.clear();
        running_=ready_=false;
        candidates_.clear();
        table_->setRowCount(0);
        preview_->clear();
        current_->clear();
        status_->clear();
        file_->clear();
        updateActions();
    }

    void LyricsPage::Bind()
    {
        if (!view_) return;
        const auto Rows=view_->Targets(Kind::Audio);
        targets_->Bind(view_,Kind::Audio,Rows,true);
        auto* Model=view_->Model();
        bool Same=songs_.size()==Rows.size();
        bool Ready=!Rows.isEmpty();
        for (int I=0;I<Rows.size();++I) {
            const auto& R=Model->Row(Rows[I]);
            Same=Same && songs_[I].path_==R.path_;
            Ready&=R.detailed_;
        }
        if (Same && ready_==Ready) {
            current();
            return;
        }
        reset();
        if (Rows.isEmpty()) return;
        ready_=Ready;
        const bool Single=Rows.size()==1;
        for (int Row : Rows) {
            const auto& R=Model->Row(Row);
            positions_.insert(R.path_,int(songs_.size()));
            Song S{R.path_};
            S.field_=Supports(R.path_,"tag.lyrics") && !R.original_.truncated_;
            songs_.append(S);
        }
        preview_->setVisible(Single);
        progress_->setVisible(!Single);
        retry_->setVisible(!Single);
        if (Single) {
            table_->setColumnCount(5);
            table_->setHorizontalHeaderLabels({tr("종류"),tr("제목"),tr("아티스트"),tr("앨범"),tr("길이 차이")});
            const auto& R=Model->Row(Rows.first());
            const auto Seconds=qRound64(Strings(R.Value("tag.duration")).value(0).toLongLong()/1000.0);
            file_->setText(R.name_+QString(" · %1:%2").arg(Seconds/60).arg(Seconds%60,2,10,QChar('0')));
            hint_->setText(tr("가사 필드에는 일반 가사, %1 에는 싱크 가사. 적용하면 바뀐 값으로 표시되고 Ctrl+S 때 함께 씁니다.")
                .arg(QFileInfo(R.LrcPath()).fileName()));
        } else {
            table_->setColumnCount(4);
            table_->setHorizontalHeaderLabels({tr("파일"),tr("결과"),tr("길이 차이"),tr("적용")});
            hint_->setText(tr("길이 차이가 ±2초 안인 후보만 자동으로 고릅니다. 이미 가사가 있는 곡은 건너뜁니다."));
            table_->setRowCount(int(songs_.size()));
            for (int I=0;I<songs_.size();++I) render(I);
        }
        table_->setMaximumHeight(Single ? 190 : QWIDGETSIZE_MAX);
        auto* Header=table_->horizontalHeader();
        Header->setSectionResizeMode(QHeaderView::ResizeToContents);
        const int Badge=Single ? 0 : 1;
        Header->setSectionResizeMode(Badge,QHeaderView::Fixed);
        int Width=Single ? 74 : 96;
        QStringList Labels{QObject::tr("연주곡"),QObject::tr("싱크"),QObject::tr("일반")};
        if (!Single) Labels.append({QObject::tr("일반만"),tr("이미 있음"),tr("조회 실패"),tr("없음"),tr("찾는 중…")});
        for (const auto& Text : Labels)
            Width=qMax(Width,badgeSize(Text,fm::style::Tone::Mute).width()+12);
        Header->resizeSection(Badge,Width);
        if (Single) {
            for (int I=1;I<=3;++I) Header->setSectionResizeMode(I,QHeaderView::Stretch);
        } else Header->setSectionResizeMode(0,QHeaderView::Stretch);
        current();
        updateActions();
    }

    void LyricsPage::current()
    {
        if (!view_ || songs_.isEmpty()) return;
        const auto& Song=songs_.at(songs_.size()==1 ? 0 : qMax(0,table_->currentRow()));
        for (int Row : view_->Targets(Kind::Audio)) {
            const auto& R=view_->Model()->Row(Row);
            if (R.path_!=Song.path_) continue;
            auto Text=tr("지금 가사 · 가사 필드");
            if (QFileInfo::exists(R.LrcPath())) Text+=tr(" · LRC 파일 있음");
            if (!R.pendingLrc_.isEmpty()) Text+=tr(" · .lrc 저장 대기");
            if (!Song.field_) Text+=tr(" · 필드 제외");
            existing_->setText(Text);
            current_->setPlainText(Strings(R.Value("tag.lyrics")).join('\n'));
            break;
        }
    }

    void LyricsPage::stop()
    {
        client_->CancelAll(this);
        queue_.clear();
        running_=false;
        for (int I=0;I<songs_.size();++I) if (songs_[I].state_==State::Searching) {
            songs_[I].state_=State::Pending;
            if (songs_.size()>1) render(I);
        }
        if (songs_.size()==1) status_->clear();
        updateActions();
    }

    void LyricsPage::search(bool Retry)
    {
        if (!view_ || !ready_) return;
        if (running_) {
            // Only the current request advances next(). A retry joins the tail
            // and remains Missing until dispatched, even if Stop clears the queue.
            if (Retry) {
                for (const auto& S : songs_) if (S.state_==State::Missing && !queue_.contains(S.path_))
                    queue_.enqueue(S.path_);
                updateActions();
            }
            return;
        }
        const bool Single=songs_.size()==1;
        days_=LookupOptions()["days"].toInt(30);
        if (Single) {
            candidates_.clear();
            table_->setRowCount(0);
            preview_->clear();
            status_->setText(tr("찾는 중…"));
        }
        for (int Row : view_->Targets(Kind::Audio)) {
            const auto& R=view_->Model()->Row(Row);
            const int I=positions_.value(R.path_,-1);
            if (I<0) continue;
            auto& S=songs_[I];
            if (Retry && S.state_!=State::Missing) continue;
            const auto Get=[&](const QString& Key){return Strings(R.Value("tag."+Key)).value(0);};
            S.track_={Get("title"),Get("artist"),Get("album"),Get("duration").toLongLong()};
            if (S.track_.title_.isEmpty()) S.track_.title_=QFileInfo(R.name_).completeBaseName();
            S.result_={};
            S.checked_=false;
            if (R.original_.state_!=meta::ReadState::Hit) {
                S.state_=State::Failed;
                if (Single) status_->setText(tr("파일을 읽을 수 없습니다."));
            } else if (!Single && (!R.Value("tag.lyrics").isEmpty() || !R.pendingLrc_.isEmpty() || QFileInfo::exists(R.LrcPath())))
                S.state_=State::Existing;
            else {
                S.state_=State::Pending;
                queue_.enqueue(R.path_);
            }
            if (!Single) render(I);
        }
        running_=true;
        next();
    }

    void LyricsPage::next()
    {
        if (queue_.isEmpty()) {
            running_=false;
            updateActions();
            return;
        }
        const auto Path=queue_.dequeue();
        const int I=positions_.value(Path);
        auto& S=songs_[I];
        S.state_=State::Searching;
        const bool Single=songs_.size()==1;
        if (!Single) render(I);
        updateActions();
        FindLyrics(client_,this,S.track_,Single,days_,[this,Path,Single](QList<Lyrics> Items,QString Error) {
            if (!view_ || !running_ || !positions_.contains(Path)) return;
            const int At=positions_.value(Path);
            auto& Song=songs_[At];
            Song.state_=!Error.isEmpty() ? State::Failed : Items.isEmpty() ? State::Missing : State::Found;
            if (Single) {
                showCandidates(Items);
                if (!Error.isEmpty()) status_->setText(tr("조회 실패"));
            } else {
                Song.result_=Items.value(0);
                Song.checked_=Song.result_.Matches() && !Song.result_.instrumental_;
                render(At);
            }
            next();
        });
    }

    void LyricsPage::showCandidates(QList<Lyrics> Items)
    {
        candidates_=std::move(Items);
        table_->setRowCount(int(candidates_.size()));
        int Matches=0,Best=-1;
        for (int I=0;I<candidates_.size();++I) {
            const auto& L=candidates_[I];
            int Column=0;
            for (const auto& Text : {kind(L,true),L.title_,L.artist_,L.album_,difference(L)})
                table_->setItem(I,Column++,new QTableWidgetItem(Text.isEmpty() ? "—" : Text));
            badge(table_->item(I,0),L);
            if (!L.Matches()) table_->item(I,4)->setForeground(fm::style::themeColorsFor(this)[fm::style::Token::Warn]);
            else if (!L.instrumental_) {
                ++Matches;
                if (Best<0 || qAbs(*L.difference_)<qAbs(*candidates_[Best].difference_)) Best=I;
            }
        }
        status_->setText(candidates_.isEmpty() ? tr("없음") : tr("후보 %1 · 길이가 맞는 것 %2").arg(candidates_.size()).arg(Matches));
        table_->setCurrentCell(Best,0);
    }

    bool LyricsPage::writable(const Song& S,const Lyrics& L) const
    {
        const int Mode=destination_->currentIndex();
        return (Mode!=2 && S.field_ && !L.plain_.isEmpty()) || (Mode!=1 && !L.synced_.isEmpty());
    }

    void LyricsPage::render(int Index)
    {
        const QSignalBlocker Block(table_);
        const auto& S=songs_[Index];
        const auto& L=S.result_;
        const auto StateText=[&] {
            switch (S.state_) {
            case State::Existing: return tr("이미 있음");
            case State::Searching: return tr("찾는 중…");
            case State::Missing: return tr("없음");
            case State::Found: return kind(L,false);
            case State::Failed: return tr("조회 실패");
            default: return QString();
            }
        };
        table_->setItem(Index,0,new QTableWidgetItem(QFileInfo(S.path_).fileName()));
        table_->setItem(Index,1,new QTableWidgetItem(StateText()));
        table_->setItem(Index,2,new QTableWidgetItem(difference(L)));
        if (S.state_!=State::Pending && S.state_!=State::Searching)
            badge(table_->item(Index,1),L,S.state_==State::Existing,S.state_==State::Missing || S.state_==State::Failed);
        auto* Check=new QTableWidgetItem;
        if (writable(S,L)) Check->setCheckState(S.checked_ ? Qt::Checked : Qt::Unchecked);
        else if (S.state_==State::Existing) {
            Check->setCheckState(Qt::Unchecked);
            Check->setFlags(Qt::NoItemFlags);
        } else Check->setText("—");
        table_->setItem(Index,3,Check);
        if (S.state_==State::Searching) for (int Column=0;Column<4;++Column)
            table_->item(Index,Column)->setData(Qt::UserRole+2,true);
    }

    void LyricsPage::updateActions()
    {
        const bool Single=songs_.size()==1;
        static_cast<Button*>(find_)->setRole(running_ ? Button::Normal : Button::Primary);
        find_->setText(running_ ? tr("중지") : tr("LRCLIB 에서 찾기"));
        find_->setEnabled(ready_ && client_->Available(Service::LRCLIB));
        int Count=0,Found=0,Missing=0,Finished=0;
        if (Single) {
            Count=writable(songs_.first(),candidates_.value(table_->currentRow()));
            apply_->setText(tr("적용"));
        } else if (!songs_.isEmpty()) {
            for (const auto& S : songs_) {
                Count+=S.checked_ && writable(S,S.result_);
                Found+=S.state_==State::Found;
                Missing+=S.state_==State::Missing;
                Finished+=S.state_!=State::Searching && S.state_!=State::Pending;
            }
            status_->setText(tr("%1 / %2 확인 · 찾음 %3 · 없음 %4").arg(Finished).arg(songs_.size()).arg(Found).arg(Missing));
            if (!running_) file_->clear();
            progress_->setRange(0,int(songs_.size()));
            progress_->setValue(Finished);
            apply_->setText(tr("고른 %1곡 적용").arg(Count));
        }
        if (!client_->Available(Service::LRCLIB)) status_->setText(tr("이 빌드에서 사용할 수 없음"));
        retry_->setEnabled(Missing && std::any_of(songs_.cbegin(),songs_.cend(),[this](const Song& S) {
            return S.state_==State::Missing && !queue_.contains(S.path_);
        }));
        apply_->setEnabled(ready_ && Count>0 && (!Single || !running_));
    }

    void LyricsPage::apply()
    {
        if (!view_ || !ready_ || (running_ && songs_.size()==1)) return;
        auto* Model=view_->Model();
        int Applied=0;
        for (int Row : view_->Targets(Kind::Audio)) {
            auto& R=Model->Row(Row);
            const int I=positions_.value(R.path_,-1);
            if (I<0 || !R.detailed_ || R.original_.state_!=meta::ReadState::Hit) continue;
            const auto& S=songs_[I];
            const bool Single=songs_.size()==1;
            if (!Single && !S.checked_) continue;
            const auto L=Single ? candidates_.value(table_->currentRow()) : S.result_;
            if (!writable(S,L)) continue;
            if (destination_->currentIndex()!=2 && S.field_ && !L.plain_.isEmpty() &&
                !Model->Apply({Row},{{"tag.lyrics",{{L.plain_}}}})) continue;
            if (destination_->currentIndex()!=1 && !L.synced_.isEmpty()) {
                R.pendingLrc_=L.synced_;
                Model->Notify(Row);
            }
            ++Applied;
        }
        view_->RefreshForm();
        view_->Report(tr("가사 %1곡 적용").arg(Applied));
        current();
    }
}
