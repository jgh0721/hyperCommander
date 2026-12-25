#include "stdafx.h"
#include "resultView.hpp"

/// 모듈
#include "searchStyle.hpp"
#include "core/searchText.hpp"
#include "runtime/snippetRequests.hpp"
#include "runtime/fontBinding.hpp"

/// 고유 라이브러리
#include "UniqueLibs/productFont.hpp"
#include "UniqueLibs/ProductDefaults_Search.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <numeric>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QHelpEvent>
#include <QToolTip>

namespace hc::search
{
    ResultView::ResultView(SearchSession* Session, const QJsonObject& Pages, const QJsonObject& Product, QWidget* Parent)
        : QWidget(Parent), session_(Session), list_(Pages["list"].toObject())
    {
        using namespace fm::filelist;
        setObjectName("results");
        auto* Layout = new QVBoxLayout(this);
        Layout->setSpacing(0);
        Layout->setContentsMargins(1,1,1,1);
        head_ = new Strip(this,"resultHeader",33,[this](QPainter& P,const Colors&,QRect) { drawHeader(P); });
        head_->setMouseTracking(true);
        Layout->addWidget(head_);
        grid_ = new FileListView(this);
        model_ = new ResultModel(session_->Cache(),this);
        model_->snippets_[0] = new SnippetRequests(session_->Reader(),this);
        connect(session_,&SearchSession::rearranging,this,[this] { Remember(); moved_ = true; });
        grid_->setObjectName("resultGrid");
        delegate_ = new ResultDelegate(grid_,model_);
        grid_->setFlatDelegate(delegate_);
        connect(grid_,&FileListView::twoLineChanged,this,[this](bool Two) {
            delegate_->two_ = Two;
            layoutColumns();
            if (Current() >= 0) grid_->setCursorRow(Current());
            grid_->cellViewport()->update();
        });
        Apply(Pages,Product);
        grid_->setModel(model_);
        head_->installEventFilter(this);
        grid_->focusProxy()->installEventFilter(this);
        grid_->cellViewport()->installEventFilter(this);
        Layout->addWidget(grid_,1);
        connect(model_->snippets_[0],&SnippetRequests::changed,this,[this] { grid_->cellViewport()->update(); });
        // 격자는 새 목록의 스크롤 범위를 조금 뒤에 정한다. 그때 다시 맞춘다.
        connect(grid_,&fm::filelist::FileListView::visibleRowsChanged,this,[this] { if (offset_ >= 0) scrollTo(offset_); });
        connect(grid_,&FileListView::visibleRowsChanged,this,&ResultView::visibleRows);
        connect(grid_,&FileListView::visibleRowsChanged,this,&ResultView::requestPage);
        foot_ = new Strip(this,"resultFooter",24,[this](QPainter& P,const Colors& C,QRect R) {
            P.fillRect(0,0,R.width(),1,C[T::Line]);
            P.setFont(face(this,12));
            P.setPen(C[T::Fg2]);
            P.drawText(R.adjusted(16,1,-16,0),Qt::AlignVCenter | Qt::AlignLeft,left_);
            P.drawText(R.adjusted(16,1,-16,0),Qt::AlignVCenter | Qt::AlignRight,right_);
        });
        Layout->addStretch(0);
        Layout->addWidget(foot_);
    }

    void ResultView::Apply(const QJsonObject& Pages,const QJsonObject& Product)
    {
        using namespace fm::filelist;
        list_ = Pages["list"].toObject();
        const auto Values = Pages["font"].toObject();
        const FontBinding Fonts(Values,Product);
        screen_ = Values["list"].toObject()["mode"]=="screen";
        delegate_->name_ = Fonts.list_;
        delegate_->meta_ = Fonts.other_;
        delegate_->mono_ = Fonts.mono_;
        if (!screen_) delegate_->mono_.setPixelSize(Fonts.other_.pixelSize());
        delegate_->highlight_ = list_["highlight"].toBool(true);
        header_ = Fonts.header_;
        head_->setFixedHeight(std::max(33,QFontMetrics(header_).height()+5));
        ListAppearance Appearance;
        Appearance.fontPx = Fonts.list_.pixelSize();
        Appearance.fontFamily = Fonts.list_.family();
        Appearance.density = list_["density"]=="compact" ? RowDensity::Compact :
            list_["density"]=="spacious" ? RowDensity::Relaxed : RowDensity::Normal;
        grid_->setAppearance(Appearance);
        SetLines(list_["lines"].toInt());
        layoutColumns();
        if (Current()>=0) grid_->setCursorRow(Current());
        grid_->cellViewport()->update();
    }

    void ResultView::paintEvent(QPaintEvent*)
    {
        QPainter P(this);
        const auto& C = themeColorsFor(this);
        frame(P,rect(),C[T::Surface],C[T::Line],8);
    }

    void ResultView::visibleRows()
    {
        const auto State = session_->Status();
        const bool Active = State == IndexSession::State::Results || State == IndexSession::State::Reading;
        auto* View = grid_->cellViewport();
        const bool Visible = Active && View->isVisible() && View->height() > 0 && Pitch() > 0
            && (delegate_->two_ || this->Visible(ResultModel::Path));
        // FileListView와 같은 기준으로 부분 노출 행도 포함한다. 모델 교체와 숨김 때도 범위를 다시 읽는다.
        const int Offset = grid_->scrollOffset();
        const int First = Visible ? Offset/Pitch() : -1;
        const int Last = Visible ? (Offset+View->height()-1)/Pitch() : -1;
        for (auto It = model_->snippets_.cbegin(); It != model_->snippets_.cend(); ++It)
            It.value()->Visible(query_,session_->Cache().Rows(),First,Last,session_->Snippets(It.key()));
    }

    ResultView::Mark ResultView::markAt(int Row) const
    {
        const auto& Rows = session_->Cache().Rows();
        if (Row < 0 || Row >= Rows.size()) return {};
        Mark Found{Rows[Row].source_,Rows[Row].path_};
        while (--Row >= 0 && Rows[Row].source_ == Found.source_ && Rows[Row].path_ == Found.path_) ++Found.occurrence_;
        return Found;
    }

    void ResultView::Remember()
    {
        // 앞서 적어 둔 것을 아직 다 찾지 못했으면 그대로 둔다. 지금 목록에는 그 행이 없다.
        if (kept_) return;
        const int Offset = grid_->scrollOffset(), Row = Offset/std::max(1,Pitch());
        Kept Now;
        for (const int I : Selected()) Now.selection_.append(markAt(I));
        Now.current_ = markAt(Current());
        Now.anchor_ = markAt(anchor_);
        // 아무것도 고르지 않고 맨 위를 보고 있었다면 새 목록도 맨 위부터 보인다.
        if (Offset || !Now.selection_.empty()) {
            Now.top_ = markAt(Row);
            Now.inset_ = Offset-Row*Pitch();
        }
        kept_ = Now;
    }

    void ResultView::restore()
    {
        if (!kept_) return;
        const auto& Rows = session_->Cache().Rows();
        qsizetype Wanted = kept_->selection_.size() + int(!kept_->top_.path_.isEmpty());
        QMultiHash<QString,int> Where;
        QSet<QString> Paths{kept_->top_.path_};
        for (const auto& Item : std::as_const(kept_->selection_)) Paths.insert(Item.path_);
        if (Wanted) for (int I = 0; I < Rows.size(); ++I)
            if (Paths.contains(Rows[I].path_)) Where.insert(Rows[I].path_,I);
        const auto Row = [&](const Mark& Item) {
            if (!Item.path_.isEmpty()) for (auto [It,End] = Where.equal_range(Item.path_); It != End; ++It)
                if (markAt(*It) == Item) return *It;
            return -1;
        };
        for (const auto& Item : std::as_const(kept_->selection_)) {
            const int Now = Row(Item);
            if (Now < 0) continue;
            delegate_->selection_.insert(Now);
            --Wanted;
        }
        if (const int Now = Row(kept_->current_); Now >= 0) {
            delegate_->current_ = Now;
            grid_->setCursorRow(Now);
        }
        if (const int Now = Row(kept_->anchor_); Now >= 0) anchor_ = Now;
        if (const int Now = Row(kept_->top_); Now >= 0) {
            scrollTo(Now*Pitch()+kept_->inset_);
            --Wanted;
        }
        // 다음 쪽에 있을 행은 그 쪽이 올 때까지 기다린다.
        moved_ = Wanted > 0 && !session_->Cache().Complete();
        if (!moved_) kept_.reset();
    }

    void ResultView::scrollTo(int Offset)
    {
        grid_->setScrollOffset(Offset);
        // 격자가 새 행의 높이를 아직 재지 않았으면 끝에서 멈춘다. 행이 충분할 때만 재고 난 뒤 다시 옮긴다.
        const bool Enough = qint64(Pitch())*model_->rowCount()-grid_->cellViewport()->height() >= Offset;
        offset_ = Enough && grid_->scrollOffset() != Offset ? Offset : -1;
    }

    void ResultView::syncPeers()
    {
        delegate_->lost_.clear();
        model_->names_.clear();
        for (const auto& Pc : session_->Computers()) {
            model_->names_.insert(Pc.number_,Pc.name_);
            if (Pc.Lost()) delegate_->lost_.insert(Pc.number_);
            if (model_->snippets_.contains(Pc.number_)) continue;
            auto* Requests = new SnippetRequests(session_->Reader(Pc.number_),this,Pc.number_);
            connect(Requests,&SnippetRequests::changed,this,[this] { grid_->cellViewport()->update(); });
            model_->snippets_.insert(Pc.number_,Requests);
        }
        if (many_ == session_->Many()) return;
        many_ = session_->Many();
        layoutColumns();
    }

    void ResultView::requestPage()
    {
        if (pending_) return;
        pending_ = true;
        QTimer::singleShot(0,this,[this] {
            pending_ = false;
            if (!grid_->isVisible() || session_->Status() != IndexSession::State::Results || !session_->Cache().Next()) return;
            // 합쳐진 범위 변경 후 현재 화면을 다시 본다. 한 번에 한 페이지만, 변경된 세대는 제외한다.
            // 밀려난 선택이나 맨 위 행이 다음 쪽에 있으면 화면이 차 있어도 이어 받는다.
            if (kept_ || grid_->scrollOffset()+2*grid_->height() >= qint64(Pitch())*model_->rowCount()) session_->Next();
        });
    }

    void ResultView::ResetSelection(bool Keep)
    {
        if (!Keep) { kept_.reset(); moved_ = false; offset_ = -1; }
        anchor_ = delegate_->current_ = -1;
        delegate_->selection_.clear();
    }

    void ResultView::Sync(const SearchInput& Input, bool Service, qsizetype Steps)
    {
        using State = IndexSession::State;
        const auto& Cache = session_->Cache();
        const auto Status = session_->Status();
        if (Cache.Rows().empty()) ResetSelection(Cache.Received());
        query_ = Input.query_;
        const bool Content = model_->Content();
        syncPeers();
        model_->SetCache(Cache);
        model_->Sync(query_);
        if (Content != model_->Content()) layoutColumns();
        restore();
        delegate_->dim_ = Status == State::Syntax;
        sort_ = many_ && Input.byPc_ ? int(ResultModel::Pc) : int(Input.sort_);
        descending_ = Input.descending_;
        head_->setVisible(!Service);
        grid_->setVisible(!Service);
        visibleRows();
        grid_->cellViewport()->update();
        head_->update();
        const bool Changed = Status == State::Changed;
        const auto Number = [](qsizetype N) { return QLocale(QLocale::Korean).toString(N); };
        const auto Count = Number(model_->rowCount());
        left_ = Service ? tr("연결 안 됨") : delegate_->dim_ ? tr("이전 결과 %1개").arg(Count) :
            Changed ? tr("받은 결과 %1개").arg(Count) : tr("일치 %1개").arg(Count);
        const auto Progress = Changed ? tr("남은 페이지를 받지 못함") : Cache.Complete() ? tr("모두 받음") :
            Status == State::Failed ? tr("남은 페이지를 받지 못함") : tr("받는 중");
        right_ = Service ? QString{} : Progress + " · " + ResultModel::Caption(sort_) + (descending_ ? " ↓" : " ↑");
        if (Input.query_.content_ && !Service && !Changed && !delegate_->dim_ && Status != State::Failed) {
            left_ = Cache.Complete() ? tr("내용 · 일치 %1개").arg(Count) : tr("내용 · 일치 약 %1개 (세는 중)").arg(Count);
            right_ = tr("이름순");
        }
        if (many_ && !delegate_->dim_) {
            if (view_ != Cache.View() || counted_ > Cache.Rows().size()) { perPc_.clear(); counted_ = 0; }
            view_ = Cache.View();
            for (; counted_ < Cache.Rows().size(); ++counted_) ++perPc_[Cache.Rows()[counted_].source_];
            QStringList Lost;
            QString PerPc;
            for (const auto& Pc : session_->Computers()) {
                if (Pc.Lost() && Pc.seen_) Lost << Pc.name_;
                if (Pc.link_ == SearchSession::Pc::Link::Skipped || (!Pc.seen_ && Pc.Lost())) continue;
                PerPc += " · " + Pc.name_ + ' ' + (Pc.seen_ ? Number(perPc_.value(Pc.number_))
                    + (Pc.complete_ || Pc.Lost() ? "" : "+") : tr("찾는 중"));
            }
            if (!Lost.empty()) {
                left_ = tr("받은 결과 %1개").arg(Count);
                right_ = text::LostRows.arg(Lost.join(" · ")) + " · " + right_.section(" · ",-1);
            }
            left_ += PerPc;
            if (Status == State::Failed && Cache.Rows().empty()) { left_ = tr("연결 안 됨"); right_.clear(); }
        }
        if (Steps && Status == State::Results) left_ += tr(" · 결과 안에서 %1단계").arg(Steps);
        if (Status == State::Idle && !Cache.Received()) {
            left_.clear();
            right_.clear();
        }
        foot_->setAccessibleName(left_ + ' ' + right_);
        foot_->update();
        requestPage();
    }

    void ResultView::resizeEvent(QResizeEvent* Event)
    {
        QWidget::resizeEvent(Event);
        layoutColumns();
        requestPage();
    }

    QString ResultView::widthKey() const
    {
        if (many_) return delegate_->two_ ? "peerTwoLineWidths" : screen_ ? "peerScreenWidths" : "peerWidths";
        return delegate_->two_ ? "twoLineWidths" : screen_ ? "screenWidths" : "widths";
    }

    QJsonArray ResultView::ratios() const
    {
        const auto Saved = list_[widthKey()].toArray();
        if (!many_) return Saved;
        const auto Default = defaults::search::PeerWidths()[widthKey()].toArray();
        return Saved.size() == Default.size() ? Saved : Default;
    }

    bool ResultView::Visible(int Column) const
    {
        if (Column == ResultModel::Pc) return many_;
        return !Column || (!(Column == 1 && delegate_->two_) && list_["visible"].toArray().at(Column).toBool());
    }

    QRect ResultView::Header(int Column) const
    {
        int X = 0;
        for (const int I : std::as_const(delegate_->order_)) {
            if (I == Column) break;
            X += widths_[I];
        }
        return QRect(X,0,widths_[Column],head_->height());
    }

    void ResultView::layoutColumns()
    {
        using namespace fm::filelist;
        const auto Ratios = ratios();
        using C = ResultModel::Column;
        delegate_->order_ = many_ ? QList<int>{C::Name,C::Pc,C::Path,C::Size,C::Modified,C::Attributes} :
            QList<int>{C::Name,C::Path,C::Size,C::Modified,C::Attributes,C::Pc};
        widths_.fill(0,ResultModel::Columns);
        double Total = 0;
        for (const int I : std::as_const(delegate_->order_)) {
            if (!Visible(I)) continue;
            widths_[I] = Ratios.at(I - int(delegate_->two_ && I > 1)).toInt(1);
            Total += widths_[I];
            delegate_->last_ = I;
        }
        ListColumnLayout Layout;
        int Start = 0;
        double Sum = 0;
        for (const int I : std::as_const(delegate_->order_)) {
            Sum += widths_[I];
            const int End = qRound((width()-2)*Sum/Total);
            widths_[I] = End-Start;
            Start = End;
            ListColumn Col;
            Col.modelColumn = int(Layout.columns.size());
            Col.role = I ? ListColumn::Role::Meta : ListColumn::Role::Name;
            Col.oneLine = Visible(I);
            Col.width = widths_[I];
            Col.sortable = I != ResultModel::Attributes && !(I == ResultModel::Path && model_->Content());
            Layout.columns.append(Col);
        }
        grid_->setColumnLayout(Layout);
        visibleRows();
        head_->update();
    }

    void ResultView::drawHeader(QPainter& P)
    {
        const auto& C = themeColorsFor(this);
        const auto H = head_->height()-1;
        QLinearGradient Wash(0,0,0,H);
        Wash.setColorAt(0,C[T::Head]);
        Wash.setColorAt(1,C[T::Alt]);
        P.fillRect(head_->rect(),Wash);
        P.fillRect(0,H,head_->width(),1,C[T::Line]);
        P.setFont(header_);
        for (int I = 0; I < widths_.size(); ++I) {
            if (!Visible(I)) continue;
            const auto Area = Header(I);
            P.save();
            P.setClipRect(Area);
            if (I != delegate_->last_) P.fillRect(Area.right(),0,1,H,C[T::Line]);
            auto Text = Area.adjusted(8,0,-8,-1);
            P.setPen(C[T::Fg]);
            const auto Caption = model_->Heading(I,delegate_->two_);
            const int W = P.fontMetrics().horizontalAdvance(Caption) + (sort_ == I ? 4 + P.fontMetrics().horizontalAdvance("↑") : I != ResultModel::Attributes ? 4 : 0);
            if (I == ResultModel::Size) Text.setLeft(std::max(Text.left(),Text.right()-W));
            if (I == ResultModel::Modified || I == ResultModel::Attributes) Text.adjust(std::max(0,(Text.width()-W)/2),0,0,0);
            P.drawText(Text,Qt::AlignVCenter,Caption);
            if (sort_ == I) {
                Text.setLeft(Text.left()+P.fontMetrics().horizontalAdvance(Caption)+4);
                P.setPen(C[T::Fg3]);
                P.drawText(Text,Qt::AlignVCenter,descending_ ? "↓" : "↑");
            }
            P.restore();
        }
    }

    void ResultView::SetLines(int Lines)
    {
        using fm::filelist::ViewMode;
        grid_->setViewMode(Lines == 3 ? ViewMode::Auto : Lines == 2 ? ViewMode::TwoLine : ViewMode::OneLine);
        if (list_["lines"] == Lines) return;
        list_["lines"] = Lines;
        emit preferencesChanged({{"lines",Lines}});
    }

    void ResultView::Toggle(int Column)
    {
        if (Column <= 0 || Column > ResultModel::Attributes) return;
        auto Show = list_["visible"].toArray();
        Show[Column] = !Show.at(Column).toBool();
        list_["visible"] = Show;
        layoutColumns();
        emit preferencesChanged({{"visible",Show}});
    }

    void ResultView::ResetWidths()
    {
        const auto Key = widthKey();
        list_[Key] = many_ ? defaults::search::PeerWidths()[Key] : defaults::search::Settings()["list"].toObject()[Key];
        layoutColumns();
        emit preferencesChanged({{Key,list_.value(Key)}});
    }

    void ResultView::saveWidths()
    {
        const auto Key = widthKey();
        auto Values = ratios();
        const auto Sum = std::accumulate(widths_.cbegin(),widths_.cend(),0.);
        if (Sum <= 0) return;
        double Weight = 0;
        const int Count = int(Values.size()) + int(delegate_->two_);
        for (int I = 0; I < Count; ++I)
            if (Visible(I)) Weight += Values.at(I - int(delegate_->two_ && I > 1)).toInt();
        for (int I = 0; I < Count; ++I) {
            if (delegate_->two_ && I == 1) continue;
            const int Slot = I - int(delegate_->two_ && I > 1);
            Values[Slot] = std::max(1,qRound(10000.*(Visible(I) ? widths_[I]/Sum : Values.at(Slot).toDouble()/Weight)));
        }
        list_[Key] = Values;
        layoutColumns();
        emit preferencesChanged({{Key,Values}});
    }

    void ResultView::Fit(int Column)
    {
        const int First = grid_->scrollOffset()/std::max(1,Pitch());
        const int Last = std::min(model_->rowCount(),First+grid_->height()/std::max(1,Pitch())+2);
        for (int I = 0; I < widths_.size(); ++I) {
            if (!Visible(I) || (Column >= 0 && I != Column)) continue;
            const QFontMetrics Metrics(I == ResultModel::Name ? delegate_->name_ : I == ResultModel::Attributes ? delegate_->mono_ : delegate_->meta_);
            int W = QFontMetrics(header_).horizontalAdvance(model_->Heading(I,delegate_->two_))+32;
            for (int Row = First; Row < Last; ++Row) {
                const int Pad = 16 + (I ? 0 : delegate_->two_ ? 56 : 30) + int(I == ResultModel::Path && model_->Content())*38;
                W = std::max(W,Metrics.horizontalAdvance(model_->index(Row,I).data().toString())+Pad);
            }
            if (Column >= 0) {
                const int Available = std::max(0,width()-2);
                const int Others = Available-widths_[I];
                if (Others <= 0) return;
                W = std::min(W,std::max(32,Available-32*(int(std::count_if(widths_.cbegin(),widths_.cend(),
                    [](int Value) { return Value > 0; }))-1)));
                for (int J = 0; J < widths_.size(); ++J)
                    if (I != J && Visible(J)) widths_[J] = std::max(1,qRound(widths_[J]*double(Available-W)/Others));
            }
            widths_[I] = W;
        }
        saveWidths();
    }

    QList<int> ResultView::Selected() const
    {
        auto Rows = delegate_->selection_.values();
        std::sort(Rows.begin(),Rows.end());
        return Rows;
    }

    void ResultView::Select(int Row, Qt::KeyboardModifiers Mods)
    {
        if (Row < 0 || Row >= model_->rowCount()) return;
        kept_.reset();
        moved_ = false;
        offset_ = -1;
        auto& Set = delegate_->selection_;
        if (!(Mods & Qt::ControlModifier)) Set.clear();
        if ((Mods & Qt::ShiftModifier) && anchor_ >= 0) {
            for (int I = std::min(anchor_,Row); I <= std::max(anchor_,Row); ++I) Set.insert(I);
        } else {
            anchor_ = Row;
            if (!Set.remove(Row)) Set.insert(Row);
        }
        delegate_->current_ = Set.isEmpty() ? -1 : Set.contains(Row) ? Row : *Set.cbegin();
        grid_->setCursorRow(Row);
        // 연속 End나 PgDn은 Qtitan이 새 스크롤 범위를 확정하기 전에도 올 수 있다.
        if (Row == model_->rowCount()-1 && session_->Status() == IndexSession::State::Results && session_->Cache().Next())
            session_->Next();
        grid_->cellViewport()->update();
        emit selectionChanged();
    }

    bool ResultView::Navigate(QKeyEvent* Key)
    {
        if (!model_->rowCount() || QApplication::activePopupWidget()) return false;
        int Row = Current();
        const int Page = std::max(1,grid_->height()/std::max(1,Pitch()));
        switch (Key->key()) {
        case Qt::Key_Up: --Row; break;
        case Qt::Key_Down: ++Row; break;
        case Qt::Key_PageUp: Row -= Page; break;
        case Qt::Key_PageDown: Row += Page; break;
        case Qt::Key_Home: Row = 0; break;
        case Qt::Key_End: Row = model_->rowCount()-1; break;
        default: return false;
        }
        grid_->setFocus();
        Select(std::clamp(Row,0,model_->rowCount()-1),Key->modifiers() & Qt::ShiftModifier);
        return true;
    }

    bool ResultView::eventFilter(QObject* Object, QEvent* Event)
    {
        const auto Type = Event->type();
        if ((Type == QEvent::Show || Type == QEvent::Hide || Type == QEvent::Resize) && Object == grid_->cellViewport())
            visibleRows();
        if (Type == QEvent::KeyPress) {
            auto* Key = static_cast<QKeyEvent*>(Event);
            if (Navigate(Key)) return true;
            const auto Mods = Key->modifiers();
            if (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter) {
                emit command(Mods & Qt::ShiftModifier ? "shell" : Mods & Qt::AltModifier ? "properties" :
                    Mods & Qt::ControlModifier ? "location" : "open");
                return true;
            }
            if (Key->key() == Qt::Key_C && (Mods & Qt::ControlModifier)) {
                emit command(Mods & Qt::ShiftModifier ? "full" : "copyFiles");
                return true;
            }
            if (Key->matches(QKeySequence::SelectAll)) {
                Select(0);
                Select(model_->rowCount()-1,Qt::ShiftModifier);
                return true;
            }
            if (Key->key() == Qt::Key_Menu && Current() >= 0) {
                emit contextRequested(-1,grid_->mapToGlobal(QPoint{16,(Current()+1)*Pitch()-grid_->scrollOffset()}));
                return true;
            }
        }
        if (Type == QEvent::ToolTip && model_->Content() && Object == grid_->cellViewport()) {
            auto* Tip = static_cast<QHelpEvent*>(Event);
            const int Row = (grid_->scrollOffset()+Tip->pos().y())/std::max(1,Pitch());
            const auto Path = model_->index(Row,0).data(Qt::ToolTipRole).toString();
            if (!Path.isEmpty()) QToolTip::showText(Tip->globalPos(),Path,grid_->cellViewport());
            else QToolTip::hideText();
            return true;
        }
        if (Type == QEvent::ContextMenu) return true;
        if (Type == QEvent::Leave && Object == head_) head_->unsetCursor();
        if (Type != QEvent::MouseButtonPress && Type != QEvent::MouseButtonDblClick &&
            Type != QEvent::MouseMove && Type != QEvent::MouseButtonRelease) return false;
        auto* Mouse = static_cast<QMouseEvent*>(Event);
        const auto At = Mouse->position().toPoint();
        const bool Right = Mouse->button() == Qt::RightButton;
        if (Object == head_) {
            if (drag_ >= 0) {
                if (Type == QEvent::MouseButtonRelease) {
                    const auto& Order = delegate_->order_;
                    auto Slot = Order.indexOf(drag_)+1;
                    while (!Visible(Order[Slot])) ++Slot;
                    const int Next = Order[Slot];
                    const int Total = original_ + widths_[Next];
                    if (Total >= 64) {
                        widths_[drag_] = std::clamp(original_+At.x()-start_,32,Total-32);
                        widths_[Next] = Total-widths_[drag_];
                        saveWidths();
                    }
                    drag_ = -1;
                }
                return true;
            }
            head_->unsetCursor();
            head_->setToolTip(Header(4).contains(At) ? tr("색인기는 속성으로 정렬하지 않습니다") :
                model_->Content() && Header(1).contains(At) ? tr("보이는 행만 색인기에 발췌를 요청 — 경로는 말풍선 · 미리 보기 속성") : QString{});
            for (int I = 0; I < widths_.size(); ++I) {
                if (!Visible(I)) continue;
                const auto R = Header(I);
                if (!Right && I != delegate_->last_ && std::abs(At.x()-R.right()) <= 3) {
                    head_->setCursor(Qt::SplitHCursor);
                    if (Type == QEvent::MouseButtonPress) { drag_ = I; start_ = At.x(); original_ = widths_[I]; }
                    if (Type == QEvent::MouseButtonDblClick) Fit(I);
                    return true;
                }
                if (!R.contains(At) || Type != QEvent::MouseButtonPress) continue;
                if (Right) emit contextRequested(I,Mouse->globalPosition().toPoint());
                else if (I != ResultModel::Attributes && !(I == ResultModel::Path && model_->Content())) emit sortRequested(I,sort_ == I && !descending_);
                return true;
            }
            return false;
        }
        if (Object != grid_->cellViewport() || Type == QEvent::MouseMove || Type == QEvent::MouseButtonRelease) return false;
        const int Row = (grid_->scrollOffset()+At.y())/std::max(1,Pitch());
        if (Row < 0 || Row >= model_->rowCount()) return false;
        grid_->setFocus();
        if (!Right || !delegate_->selection_.contains(Row)) Select(Row,Right ? Qt::NoModifier : Mouse->modifiers());
        if (Right) {
            if (Mouse->modifiers() & Qt::ShiftModifier) emit command("shell");
            else emit contextRequested(-1,Mouse->globalPosition().toPoint());
        } else if (Type == QEvent::MouseButtonDblClick) emit command("open");
        return true;
    }
}
