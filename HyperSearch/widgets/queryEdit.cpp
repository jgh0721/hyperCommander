#include "stdafx.h"
#include "queryEdit.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QInputMethodEvent>
#include <QTextCharFormat>

namespace hc::search
{
    SearchQueryEdit::SearchQueryEdit(QWidget* Parent) : FindBox(Parent)
    {
        setObjectName("query");
        setAccessibleName(tr("검색어"));
        setClearButtonEnabled(false);
        for (auto* Action : actions()) Action->setVisible(false);
        setFrame(false);
        // 투명 배경의 스타일 시트가 변경 전 팔레트를 보관하므로 테마와 함께 글자색도 갱신한다.
        const auto ApplyColors = [this] {
            const auto Ink = fm::style::themeColorsFor(this)[fm::style::Token::Fg];
            setStyleSheet(QStringLiteral("QLineEdit { background: transparent; padding: 0; border: none; color: %1; }").arg(Ink.name()));
            schedule();
        };
        ApplyColors();
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, ApplyColors, Qt::QueuedConnection);
        setMaxLength(4096);
        auto Font = font();
        Font.setPixelSize(16);
        setFont(Font);
        connect(this, &QLineEdit::textEdited, this, [this] { if (!composing_) emit committed(); });
        connect(this, &QLineEdit::cursorPositionChanged, this, &SearchQueryEdit::schedule);
    }

    void SearchQueryEdit::SetSyntax(const Query& Parsed)
    {
        spans_ = Parsed.spans_;
        schedule();
    }

    void SearchQueryEdit::focusInEvent(QFocusEvent* Event)
    {
        FindBox::focusInEvent(Event);
        parentWidget()->update();
        schedule();
    }

    void SearchQueryEdit::focusOutEvent(QFocusEvent* Event)
    {
        FindBox::focusOutEvent(Event);
        parentWidget()->update();
    }

    // MaskEdit와 같이 TextFormat 속성은 캐럿 상대 UTF-16 좌표이며 조합 중에는 보내지 않는다.
    void SearchQueryEdit::schedule()
    {
        if (scheduled_ || applying_) return;
        scheduled_ = true;
        QTimer::singleShot(0, this, [this] {
            scheduled_ = false;
            if (composing_) return;
            const auto& Colors = fm::style::themeColorsFor(this);
            using T = fm::style::Token;
            QList<QInputMethodEvent::Attribute> Attributes;
            for (const auto& Part : std::as_const(spans_)) {
                if (Part.role_ == Role::Value && !Part.error_) continue;
                QTextCharFormat Format;
                if (Part.role_ != Role::Value)
                    Format.setForeground(Colors[Part.role_ == Role::Key ? T::AccentFg :
                        Part.role_ == Role::Negation ? T::Danger : T::Fg3]);
                if (Part.role_ == Role::Key || Part.role_ == Role::Negation) Format.setFontWeight(QFont::DemiBold);
                if (Part.error_) {
                    Format.setUnderlineColor(Colors[T::Danger]);
                    Format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
                }
                Attributes.append({QInputMethodEvent::TextFormat, int(Part.range_.start_) - cursorPosition(),
                    int(Part.range_.length_), Format});
            }
            QInputMethodEvent Format(QString(), Attributes);
            QScopedValueRollback Guard(applying_, true);
            QCoreApplication::sendEvent(this, &Format);
        });
    }

    void SearchQueryEdit::inputMethodEvent(QInputMethodEvent* Event)
    {
        if (applying_) { FindBox::inputMethodEvent(Event); return; }
        const auto Before = text();
        composing_ = true;
        FindBox::inputMethodEvent(Event);
        composing_ = !Event->preeditString().isEmpty();
        if (composing_) emit composing();
        else {
            schedule();
            if (Before != text() || !Event->commitString().isEmpty()) emit committed();
        }
    }
}
