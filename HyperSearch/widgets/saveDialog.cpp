#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "refineBar.hpp"
#include "saveFrame.hpp"
#include "core/searchText.hpp"

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QLineEdit>
#include <QShortcut>

namespace hc::search
{
    namespace
    {
        class SaveDialog final : public QDialog
        {
        public:
            SaveDialog(QWidget* Parent, SavedSearch Item, SearchHistory History, QString Scope, QString Mono, QString Recent)
                : QDialog(Parent,Qt::Dialog | Qt::FramelessWindowHint), item_(std::move(Item)), history_(std::move(History))
            {
                setWindowTitle(tr("지금 검색 저장"));
                setObjectName("saveDialog");
                SaveHeader(this,480,fm::ui::glyph::Star,tr("저장한 검색은 즐겨찾기 메뉴와 자동 완성%1에 나옵니다.").arg(Recent.trimmed()));
                name_ = new QLineEdit(item_.name_,this);
                name_->setObjectName("saveName");
                name_->setAccessibleName(tr("이름(N)"));
                name_->setGeometry(145,133,318,32);
                auto Highlight = name_->palette();
                Highlight.setColor(QPalette::Highlight,themeColorsFor(this)[T::AccentSoft]);
                Highlight.setColor(QPalette::HighlightedText,themeColorsFor(this)[T::Fg]);
                name_->setPalette(Highlight);
                name_->setTextMargins(6,0,6,0);
                auto* Search = new QLineEdit(item_.query_,this);
                Search->setObjectName("saveQuery");
                Search->setAccessibleName(tr("검색어"));
                Search->setReadOnly(true);
                Search->setFont(QFont(Mono));
                auto Font = Search->font();
                Font.setPixelSize(13);
                Search->setFont(Font);
                Search->setTextMargins(6,0,6,0);
                Search->setCursorPosition(0);
                auto* ScopeText = new QLabel(Scope,this);
                ScopeText->setToolTip(Scope);
                auto* Cancel = new BarButton(this,"cancel","취소(C)",83,32);
                Cancel->setShortcut(QKeySequence("Alt+C"));
                connect(Cancel,&QToolButton::clicked,this,&QDialog::reject);
                auto* Ok = new BarButton(this,"confirm","확인(O)",85,32,BarButton::Primary);
                Ok->setShortcut(QKeySequence("Alt+O"));
                connect(Ok,&QToolButton::clicked,this,&QDialog::accept);
                connect(name_,&QLineEdit::returnPressed,Ok,&QToolButton::click);
                connect(new QShortcut(QKeySequence("Alt+N"),this),&QShortcut::activated,name_,[this] { name_->setFocus(); name_->selectAll(); });
                auto Validate = [this,Search,ScopeText,Ok,Cancel] {
                    auto Copy = history_;
                    item_.name_ = name_->text();
                    const auto Error = Copy.Save(item_);
                    offset_ = Error.isEmpty() ? 0 : 48;
                    name_->setAccessibleDescription(Error);
                    fm::style::setInvalid(name_,!Error.isEmpty());
                    Ok->setEnabled(Error.isEmpty());
                    setFixedSize(480,342+offset_);
                    Search->setGeometry(145,181+offset_,318,32);
                    ScopeText->setGeometry(145,235+offset_,318,20);
                    Cancel->move(288,294+offset_);
                    Ok->move(378,294+offset_);
                    update();
                };
                connect(name_,&QLineEdit::textChanged,this,Validate);
                Validate();
                name_->setFocus();
                name_->selectAll();
            }

            SavedSearch Item() const { return item_; }

        protected:
            void paintEvent(QPaintEvent*) override
            {
                const auto& C = themeColorsFor(this);
                QPainter P(this);
                PaintSaveFrame(P,this,C);
                P.setPen(C[T::Fg2]);
                P.drawText(QRect(17,97,446,20),Qt::AlignVCenter,tr("저장한 검색의 이름을 지정해 주세요:"));
                P.setPen(C[T::Fg]);
                P.drawText(QRect(17,139,112,20),Qt::AlignVCenter,tr("이름(N)"));
                P.drawText(QRect(17,187+offset_,112,20),Qt::AlignVCenter,tr("검색어"));
                P.drawText(QRect(17,235+offset_,112,20),Qt::AlignVCenter,tr("범위 · 대상"));
                if (offset_) {
                    P.setPen(C[T::Danger]);
                    P.setFont(face(this,12));
                    P.drawText(QRect(145,181,318,36),Qt::TextWrapAnywhere,text::BadName);
                }
            }

        private:
            SavedSearch item_;
            SearchHistory history_;
            QLineEdit* name_;
            int offset_ = 0;
        };
    }

    void SearchWindow::save()
    {
        auto Expression = combined();
        for (const auto& Step : refine_->Stack().Steps()) Expression += " <"+Step+">";
        const auto Scope = savedScope();
        auto* Dialog = new SaveDialog(this,{query_,Expression.trimmed(),Scope,options_,input_.query_.content_},prefs_.history_,
            scopeLabel(Scope) + (input_.query_.content_ ? " · 내용" : " · 이름"),
            prefs_.pages_["font"].toObject()["mono"].toObject()["family"].toString(),KeySuffix(prefs_,"recent"));
        Dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(Dialog,&QDialog::accepted,this,[this,Dialog] {
            auto History = prefs_.history_;
            if (History.Save(Dialog->Item()).isEmpty()) persist(History);
        });
        Dialog->open();
        Dialog->move(mapToGlobal(QPoint((width()-480)/2,std::max(0,(height()-428)/2))));
    }
}
