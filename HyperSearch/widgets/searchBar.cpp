#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "queryEdit.hpp"
#include "refineBar.hpp"
#include "searchStyle.hpp"
#include "core/searchText.hpp"
#include "core/completionModel.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

namespace hc::search
{
    namespace
    {
        struct Part { QString id_, label_, tip_; int width_; };
        const QList<Part> Options{
            {"case", "Aa", "대소문자 구분 (Alt+C)", 43}, {"word", "단어", "단어 단위 (Alt+W)", 55},
            {"path", "경로", "경로까지 찾기 (Alt+P)", 55}, {"regex", ".*", "정규식 (Alt+R)", 33}
        };
    }

    void SearchWindow::buildBar(QVBoxLayout* Layout)
    {
        auto* Top = new Strip(this, "queryRow", 48);
        Layout->addWidget(Top);
        auto* Row = Top->Row();
        auto* Field = new Strip(Top, "field", 32, [this](QPainter& P, const Colors& C, QRect R) {
            const bool Bad = !input_.query_.Valid();
            frame(P, R, C[T::Field], C[Bad ? T::Danger : T::BtnLine]);
            if (Bad || edit_->hasFocus()) P.fillRect(4, 30, R.width()-8, 2, C[Bad ? T::Danger : T::Accent]);
            paintGlyph(&P, G::Search, QRect(13,8,16,16), C[T::Fg2]);
        });
        field_ = Field;
        Row->addWidget(Field, 1);
        auto* Cell = Field->Row(37,9);
        edit_ = new SearchQueryEdit(Field);
        edit_->setFixedHeight(30);
        edit_->setMinimumWidth(0);
        edit_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        Cell->addWidget(edit_, 1);
        count_ = new QLabel(Field);
        count_->setObjectName("count");
        setFace(count_,12);
        count_->setFixedHeight(16);
        Cell->addWidget(count_);
        connect(edit_, &QLineEdit::returnPressed, this, [this] {
            if (edit_->Composing()) return;
            search(true);
            if (input_.query_.Valid() && !input_.query_.pending_) {
                auto History = prefs_.history_;
                History.Record(query_, SearchHistory::Event::Enter);
                persist(History);
            }
        });

        auto Add = [this](QHBoxLayout* Line, QString Id, QString Text, int W, int H, BarButton::Kind Kind = BarButton::Normal) {
            auto* B = new BarButton(Line->parentWidget(), Id, Text, W, H, Kind);
            Line->addWidget(B);
            buttons_.insert(Id, B);
            connect(B, &QToolButton::clicked, this, [this, Id] { run(Id); });
            return B;
        };
        auto* Clear = Add(Cell,"clear",{},24,24,BarButton::Flat);
        Clear->glyph_ = G::Close;
        Clear->setAccessibleName(tr("검색어 지우기"));
        auto* History = Add(Cell,"recent",{},24,24,BarButton::Flat);
        History->glyph_ = G::ChevronDown;
        History->setAccessibleName(tr("최근 · 저장한 검색 (Alt+↓)"));
        auto* Scope = Add(Row,"scope",{},216,32,BarButton::Field);
        Scope->glyph_ = G::Drive;
        Scope->setToolTip(tr("찾을 범위 — 볼륨 전체 · HC 현재 폴더 · 즐겨찾기 폴더"));

        auto Segments = [&](QHBoxLayout* Line, QString Name, const QList<Part>& Parts, int H) {
            auto* Box = new Strip(Line->parentWidget(), Name, H, [](QPainter& P, const Colors& C, QRect R) {
                QLinearGradient Fill(0,0,0,R.height());
                Fill.setColorAt(0, mix(C[T::Btn], Qt::white, C.isDark() ? 4 : 85));
                Fill.setColorAt(1, mix(C[T::Btn], Qt::black, 7));
                frame(P, R, Fill, C[T::BtnLine]);
            });
            auto* Group = Box->Row(1,1);
            Group->setSpacing(0);
            QList<QAbstractButton*> Pieces;
            int Width = 2;
            for (const auto& Part : Parts) {
                auto* B = Add(Group,Part.id_,Part.label_,Part.width_,H-2,BarButton::Segment);
                Width += Part.width_;
                B->setCheckable(true);
                B->setToolTip(Part.tip_);
                setFace(B,H == 24 ? 12 : 15);
                B->setProperty("divide", Pieces.size()+1 != Parts.size());
                Pieces.append(B);
            }
            fm::style::setSegments(Pieces);
            Box->setFixedWidth(Width);
            Line->addWidget(Box);
        };
        Segments(Row,"options",Options,32);
        Segments(Row,"mode",{{"name","이름","이름 · 경로 (Alt+1)",55},
            {"content","내용","파일 내용 (Alt+2) · 서비스 모드에서는 쓸 수 없음",54}},32);

        auto* Bottom = new Strip(this,"conditionRow",40);
        Layout->addWidget(Bottom);
        auto* Tools = Bottom->Row(16);
        conditions_ = new Strip(Bottom,"conditions",24,[this](QPainter& P, const Colors& C, QRect R) {
            const auto& Error = input_.query_.error_;
            if (!Error.message_.isEmpty()) {
                paintGlyph(&P, G::Warning, QRect(0,4,16,16), C[T::Danger]);
                P.setFont(face(this,14));
                P.setPen(C[T::Danger]);
                P.drawText(R.adjusted(24,0,0,0), Qt::AlignVCenter, Error.message_);
                P.setPen(C[T::Fg3]);
                P.drawText(R.adjusted(32+P.fontMetrics().horizontalAdvance(Error.message_),0,0,0), Qt::AlignVCenter, text::Dim);
            } else {
                P.setFont(face(this,12));
                P.setPen(C[T::Fg3]);
                P.drawText(R,Qt::AlignVCenter,text::Condition);
                if (chips_.empty()) P.drawText(R.adjusted(32,0,0,0), Qt::AlignVCenter,
                    tr("왼쪽 필터에서 고르면 여기에 조건이 붙습니다 — 검색어에 ext: · size: · dm: 로 써도 됩니다"));
            }
        });
        Tools->addWidget(conditions_,1);
        auto* Filter = Add(Tools,"filter","필터",62,24);
        Filter->glyph_ = G::Funnel;
        Filter->setToolTip(tr("필터 창 보이기 · 숨기기"));
        auto* Preview = Add(Tools,"preview","미리 보기",90,24);
        Preview->glyph_ = G::Eye;
        Preview->setToolTip(tr("미리 보기 창 보이기 · 숨기기 (Ctrl+Q)"));
        Add(Tools,"refine","결과 안에서 찾기",152,24)->hint_ = "Ctrl+S";
        Segments(Tools,"lines",{{"one","1줄",{},44},{"two","2줄",{},43},{"autoLines","자동","목록 폭에 따라 1줄 또는 2줄로 표시",44}},24);
        Add(Tools,"send","HC 패널로 보내기",115,24)->setToolTip(tr("결과를 HC 패널의 검색 결과 탭으로 엽니다"));
        for (auto Id : {"filter","preview","refine"}) buttons_[Id]->setCheckable(true);
        syncLineButtons();
    }

    void SearchWindow::syncLineButtons()
    {
        const int Lines = prefs_.pages_["list"].toObject()["lines"].toInt();
        buttons_["one"]->setChecked(Lines == 1);
        buttons_["two"]->setChecked(Lines == 2);
        buttons_["autoLines"]->setChecked(Lines == 3);
    }

    void SearchWindow::SetConditions(QList<Condition> Chips)
    {
        counter_ = FacetCounter(groups_);
        for (const auto& Chip : Chips)
            for (const auto& G : std::as_const(groups_))
                for (const auto& O : G.options_)
                    if (O.expression_ == Chip.expression_ && O.source_ == Chip.source_) counter_.Toggle(G.id_,O.id_);
        chips_ = std::move(Chips);
        syncConditions();
    }

    void SearchWindow::updateChips()
    {
        for (auto* Button : conditions_->findChildren<QToolButton*>()) {
            Button->setObjectName({});
            Button->setToolTip({});
            Button->hide();
            Button->deleteLater();
        }
        auto* Filter = static_cast<BarButton*>(buttons_["filter"]);
        Filter->badge_ = chips_.empty() ? QString{} : QString::number(chips_.size());
        Filter->setFixedWidth(chips_.empty() ? 62 : 86);
        int X = 32;
        for (qsizetype I = 0; I < chips_.size(); ++I) {
            const auto& Item = chips_.at(I);
            const int Width = 42 + QFontMetrics(face(this,12)).horizontalAdvance(Item.key_ + Item.value_);
            auto* B = new BarButton(conditions_, "chip", Item.value_, Width, 24, BarButton::Chip);
            B->hint_ = Item.key_;
            B->move(X,0);
            X += Width+8;
            B->setToolTip(Item.expression_.isEmpty() ? Item.value_ : Item.expression_);
            B->setAccessibleName(tr("%1 %2 조건 지우기").arg(Item.key_, Item.value_));
            connect(B, &QToolButton::clicked, this, [this,I] { chips_.removeAt(I); SetConditions(chips_); });
        }
    }

    QString SearchWindow::combined() const
    {
        QStringList Terms;
        if (input_.query_.content_) Terms << QStringLiteral("content:\"%1\"").arg(input_.query_.expression_);
        else if (!query_.trimmed().isEmpty()) Terms << query_.trimmed();
        Terms << input_.conditions_;
        return Terms.join(' ');
    }

    void SearchWindow::search(bool Now)
    {
        readQuery(Now);
        beginSearch(Now);
    }

    void SearchWindow::readQuery(bool Now)
    {
        if (Now) hideCompletion();
        jump_.clear();
        query_ = edit_->text();
        const QString App = tr("HyperSearch — HC 파일 검색");
        const auto Title = query_.trimmed();
        setWindowTitle(Title.isEmpty() ? App : tr("‘%1’ — %2").arg(Title, App));
        const auto Initials = prefs_.pages_["search"].toObject()["initials"].toBool(true);
        input_.query_ = ParseQuery(query_, options_ | (Initials ? 0u : index::DisableInitials), content_);
        const auto Search = prefs_.pages_["search"].toObject();
        if (!Now && !input_.query_.Valid() && !input_.query_.content_ && Search["partialLast"].toBool(true)
            && suggesting_ && edit_->cursorPosition() == query_.size()) {
            // 끝에서 실제로 고를 수 있는 조건만 유예한다.
            input_.query_ = QuerySyntax().Update(query_,input_.query_.options_,false,choices_.Selectable());
        }
        if (input_.query_.Media() && (!session_->TagsAvailable() || (suggesting_ && !candidates_.tagsAvailable_)))
            input_.query_.error_ = {{0, query_.size()}, text::TagUnsupported};
        if (input_.query_.content_ && input_.sort_ == index::SortColumn::Path) {
            input_.sort_ = index::SortColumn::Name;
            input_.descending_ = false;
        }
        input_.scope_ = scope_;
        const auto Place = SearchScope::Parse(scope_);
        // 다른 PC의 색인기는 쓸 수 있는 옵션을 스스로 알린다. 내 PC만 찾을 때 PC 열로는 정렬하지 않는다.
        if (Place.LocalOnly()) input_.byPc_ = false;
        session_->SetScope(Place);
        edit_->SetSyntax(input_.query_);
    }

    void SearchWindow::updateBar()
    {
        const auto Key = [this](const QString& Id) { return CommandKey(prefs_,Id); };
        const auto Complete = Key("complete");
        edit_->setPlaceholderText(input_.query_.content_ ? tr("파일 내용에서 찾을 문구 — 두 글자 이상")
            : tr("이름 · 초성(ㅅㅇㄱㅎ) · ext: size: dm: path: 조건") + (Complete.isEmpty() ? QString() : tr(" — %1 도움").arg(Complete)));
        const bool Many = !SearchScope::Parse(scope_).LocalOnly();
        const auto Known = Many ? int(index::SdkOptions) : prefs_.pages_["layout"].toObject()["knownOptions"].toInt(index::SdkOptions);
        for (int I = 0; I < Options.size(); ++I) {
            auto* B = buttons_[Options[I].id_];
            B->setChecked(options_ & (1u << I));
            B->setEnabled((Known & (1u << I)) && !input_.query_.content_);
            const auto Tip = Options[I].tip_.section(" (",0,0)+KeySuffix(prefs_,Options[I].id_);
            B->setToolTip(input_.query_.content_ ? Tip + tr(" · 내용 검색에서는 쓸 수 없음")
                : !(Known & (1u << I)) ? tr("색인기가 이 검색 옵션을 지원하지 않습니다.") : Tip);
        }
        buttons_["name"]->setToolTip(tr("이름 · 경로")+KeySuffix(prefs_,"name"));
        buttons_["content"]->setToolTip(tr("파일 내용")+KeySuffix(prefs_,"content")+tr(" · 서비스 모드에서는 쓸 수 없음"));
        buttons_["preview"]->setToolTip(tr("미리 보기 창 보이기 · 숨기기")+KeySuffix(prefs_,"preview"));
        buttons_["recent"]->setAccessibleName(tr("최근 · 저장한 검색")+KeySuffix(prefs_,"recent"));
        // 내 PC가 서비스 모드여도 다른 PC의 내용은 찾을 수 있다. 찾지 못한 PC는 까닭을 띠로 알린다.
        buttons_["content"]->setEnabled(Many || !prefs_.pages_["layout"].toObject()["knownService"].toBool());
        buttons_["content"]->setChecked(input_.query_.content_);
        buttons_["name"]->setChecked(!input_.query_.content_);
        buttons_["scope"]->setText(scopeLabel());
        static_cast<BarButton*>(buttons_["scope"])->glyph_ = Many ? G::Computer : G::Drive;
        if (!computers_.empty()) buttons_["scope"]->setToolTip(Many ? peerScopeTip() : tr("찾을 범위 — 볼륨 전체 · HC 현재 폴더 · 즐겨찾기 폴더 · 등록한 PC"));
        buttons_["send"]->setEnabled(selected() && services_.bridge_);
        const auto State = session_->Status();
        const auto& Cache = session_->Cache();
        count_->setText(State == IndexSession::State::Results || State == IndexSession::State::Changed
            ? (Cache.Approximate() ? tr("약 ") : QString{}) + text::Count.arg(QLocale(QLocale::Korean).toString(Cache.Total())) : QString{});
        auto Palette = count_->palette();
        Palette.setColor(QPalette::WindowText, themeColorsFor(this)[T::Fg3]);
        count_->setPalette(Palette);
        count_->setFixedWidth(count_->fontMetrics().horizontalAdvance(count_->text()));
        for (auto* B : conditions_->findChildren<QToolButton*>()) B->setVisible(input_.query_.Valid() && !B->toolTip().isEmpty());
        conditions_->setToolTip(input_.query_.error_.message_);
        conditions_->update();
        field_->update();
    }
}
