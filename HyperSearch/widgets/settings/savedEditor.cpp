#include "stdafx.h"
#include "../settingsDialog.hpp"

/// 모듈
#include "../saveFrame.hpp"
#include "../queryEdit.hpp"
#include "../queryCompleter.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QButtonGroup>
#include <QKeyEvent>
#include <QShortcut>

namespace hc::search
{
    using namespace settingsUi;

    namespace
    {
        class SavedEditor final : public QDialog {
        public:
            SavedEditor(QWidget* Parent,int Row,const Preferences& Draft,const QList<QPair<QString,QString>>& Scopes,
                QList<PeerComputer> Computers)
                : QDialog(Parent,Qt::Dialog | Qt::FramelessWindowHint), draft_(Draft), computers_(std::move(Computers)), row_(Row)
            {
                const bool Rename = Row>=0;
                if (Rename) item_ = Draft.history_.Saved().at(Row);
                else item_.name_ = tr("새 검색");
                const int W = Rename ? 480 : 560;
                const int H = Rename ? 238 : 386;
                setObjectName("savedEditor");
                setWindowTitle(Rename ? tr("저장한 검색 이름") : tr("저장한 검색 추가"));
                setFixedSize(W,H);
                SaveHeader(this,W,Rename ? fm::ui::glyph::Rename : fm::ui::glyph::StarAdd,
                    Rename ? tr("‘%1’ 의 이름을 바꿉니다.").arg(item_.name_) : tr("이름 · 검색어 · 범위 · 찾을 대상을 정합니다."));
                name_ = new QLineEdit(item_.name_,this);
                name_->setObjectName("saveName");
                name_->setAccessibleName(tr("이름(N)"));
                name_->setGeometry(Rename ? QRect(17,125,446,32) : QRect(193,97,350,32));
                name_->setFont(face(this,15));
                name_->setTextMargins(6,0,6,0);
                auto Palette = name_->palette();
                Palette.setColor(QPalette::Highlight,themeColorsFor(this)[T::AccentSoft]);
                Palette.setColor(QPalette::HighlightedText,themeColorsFor(this)[T::Fg]);
                name_->setPalette(Palette);
                if (Rename) Label(this,tr("항목의 이름을 지정해 주세요:"),{17,97,446,20},15,T::Fg2);
                else buildQuery(Scopes);
                auto* Cancel = Button(this,"cancel",tr("취소(C)"),{W-192,H-48,83,32});
                auto* Ok = Button(this,"confirm",tr("확인(O)"),{W-102,H-48,85,32},BarButton::Primary);
                auto* Error = Label(this,{},{17,H-48,W-217,32},12,T::Danger);
                Cancel->setShortcut(QKeySequence("Alt+C"));
                Ok->setShortcut(QKeySequence("Alt+O"));
                connect(Cancel,&QAbstractButton::clicked,this,&QDialog::reject);
                connect(Ok,&QAbstractButton::clicked,this,&QDialog::accept);
                connect(name_,&QLineEdit::returnPressed,Ok,&QAbstractButton::click);
                connect(new QShortcut(QKeySequence("Alt+N"),this),&QShortcut::activated,name_,[this]{ name_->setFocus(); name_->selectAll(); });
                const auto Validate = [this,Ok,Error] {
                    item_.name_ = name_->text();
                    auto History = draft_.history_;
                    auto Problem = History.Save(item_,row_);
                    fm::style::setInvalid(name_,!Problem.isEmpty());
                    if (Problem.isEmpty() && query_) {
                        const auto Parsed = ParseQuery(query_->text(),item_.options_,item_.content_);
                        query_->SetSyntax(Parsed);
                        item_.query_ = query_->text().trimmed();
                        Problem = Parsed.error_.message_;
                    }
                    Error->setText(Error->fontMetrics().elidedText(Problem,Qt::ElideRight,Error->width()));
                    Error->setToolTip(Problem);
                    Error->setAttribute(Qt::WA_TransparentForMouseEvents,false);
                    Ok->setEnabled(Problem.isEmpty() && (!query_ || !item_.query_.isEmpty()));
                };
                connect(name_,&QLineEdit::textChanged,this,Validate);
                if (query_) {
                    connect(query_,&QLineEdit::textChanged,this,Validate);
                    connect(query_,&QLineEdit::returnPressed,Ok,&QAbstractButton::click);
                    connect(target_,&QButtonGroup::idClicked,this,[this,Validate](int Id){ item_.content_ = Id==1; Validate(); });
                }
                Validate();
                name_->setFocus();
                name_->selectAll();
            }
            SavedSearch item_;

        protected:
            void paintEvent(QPaintEvent*) override
            {
                QPainter P(this);
                PaintSaveFrame(P,this,themeColorsFor(this));
            }

            bool eventFilter(QObject* Object,QEvent* Event) override
            {
                if (Object==query_ && Event->type()==QEvent::KeyPress && !query_->Composing()) {
                    auto* Key = static_cast<QKeyEvent*>(Event);
                    if (popup_->Navigate(Key)) return true;
                    const auto Keys = draft_.pages_["keys"].toObject();
                    if (QKeySequence(Key->keyCombination())==QKeySequence(Keys["complete"].toString())) {
                        suggest(true);
                        return true;
                    }
                }
                if (Object==query_ && Event->type()==QEvent::FocusOut) popup_->hide();
                return QDialog::eventFilter(Object,Event);
            }

        private:
            void buildQuery(const QList<QPair<QString,QString>>& Scopes)
            {
                Field(this,97,tr("이름(N)"));
                Field(this,137,tr("검색어(Q)"));
                Field(this,177,tr("범위"));
                Field(this,217,tr("찾을 대상"));
                query_ = new SearchQueryEdit(this);
                query_->setGeometry(193,137,350,32);
                query_->setStyleSheet({});
                query_->setFrame(true);
                query_->setTextMargins(6,0,6,0);
                auto Font = face(this,13);
                Font.setFamily(draft_.pages_["font"].toObject()["mono"].toObject()["family"].toString());
                query_->setFont(Font);
                auto* Scope = Combo(this,"saveScope",{193,177,260,32},Scopes,{});
                connect(Scope,&QComboBox::currentIndexChanged,this,[this,Scope]{ item_.scope_=Scope->currentData().toString(); });
                target_ = new QButtonGroup(this);
                auto* Group = new Strip(this,"saveTarget",32,[](QPainter& P,const Colors& C,QRect R){
                    frame(P,R,C[T::Surface],C[T::Line]);
                });
                Group->setGeometry(193,217,350,32);
                for (int I=0;I<2;++I) {
                    auto* B = Button(Group,I ? "content" : "name",I ? tr("내용") : tr("이름"),{1+I*63,1,63,30},BarButton::Segment);
                    target_->addButton(B,I);
                    B->setCheckable(true);
                    B->setChecked(!I);
                    B->setEnabled(!I || !draft_.pages_["layout"].toObject()["knownService"].toBool());
                }
                Label(this,tr("검색 창에서 Ctrl+D 로 저장하면 지금 검색어 · 범위 · 일치 방법이 그대로 들어갑니다. 검색어 칸은 검색 창과 같은 색 · 자동 완성을 씁니다."),
                    {193,257,350,48},12,T::Fg3);
                popup_ = new QueryCompleter(this);
                popup_->setProperty("keys",draft_.pages_["keys"].toObject());
                query_->installEventFilter(this);
                connect(new QShortcut(QKeySequence("Alt+Q"),this),&QShortcut::activated,query_,[this]{ query_->setFocus(); });
                connect(query_,&SearchQueryEdit::committed,this,[this]{ suggest(false); });
                connect(query_,&SearchQueryEdit::composing,popup_,&QWidget::hide);
                connect(popup_,&QueryCompleter::dismissed,popup_,&QWidget::hide);
                connect(popup_,&QueryCompleter::chosen,this,[this,Scope](int Index){
                    const auto Item = choices_.items_.at(Index);
                    popup_->hide();
                    if (Item.savedIndex_>=0) {
                        const auto Saved = draft_.history_.Saved().at(Item.savedIndex_);
                        item_.options_ = Saved.options_;
                        if (Scope->findData(Saved.scope_)<0) Scope->addItem(ScopeText(Saved.scope_,computers_),Saved.scope_);
                        Scope->setCurrentIndex(Scope->findData(Saved.scope_));
                        target_->button(Saved.content_)->click();
                    }
                    query_->setText(choices_.Apply(query_->text(),Item));
                    query_->setCursorPosition(Item.cursor_);
                });
            }

            void suggest(bool Force)
            {
                const auto Pref = draft_.pages_["complete"].toObject();
                if (!Force && !Pref["enabled"].toBool()) return;
                CompletionInput In;
                In.source_ = query_->text();
                In.cursor_ = query_->cursorPosition();
                In.scope_ = item_.scope_;
                In.options_ = item_.options_;
                In.content_ = item_.content_;
                In.forced_ = Force;
                In.limit_ = Pref["limit"].toInt();
                In.history_ = draft_.history_;
                In.facets_ = draft_.facets_;
                In.showCounts_ = false;
                choices_ = Suggest(In);
                popup_->Present(query_,choices_,0,false);
            }

            Preferences draft_;
            QList<PeerComputer> computers_;
            int row_;
            QLineEdit* name_;
            SearchQueryEdit* query_ = nullptr;
            QueryCompleter* popup_ = nullptr;
            QButtonGroup* target_ = nullptr;
            Suggestions choices_;
        };
    }

    void SettingsDialog::editSaved(bool Rename)
    {
        const int Row = Rename ? saved_->currentRow() : -1;
        if (Rename && Row<0) return;
        auto* Dialog = new SavedEditor(this,Row,draft_,scopes(),services_.peers_.Computers());
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(Dialog,&QDialog::accepted,this,[this,Dialog,Row] {
            if (draft_.history_.Save(Dialog->item_,Row).isEmpty())
                refreshSaved(Row<0 ? draft_.history_.Saved().size()-1 : Row);
        });
        Dialog->open();
        Dialog->move(mapToGlobal(Rename ? QPoint(380,240) : QPoint(320,170)));
    }
}
