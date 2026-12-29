#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>

namespace hc::document::book
{
    // 뷰어와 별도 EPUB 본문 창에서 같은 조건으로 본체 명령을 고른다.
    inline QString HostShortcut(const QJsonObject& Keys, QWidget* Focus, const QKeyEvent& Key)
    {
        if (!Focus || Keys.isEmpty() || QApplication::activeModalWidget() || QApplication::activePopupWidget()) return {};
        // 입력 칸이 무시한 키는 부모에게 다시 배달된다. 처음 받은 칸을 계속 기준으로 삼는다.
        if (auto* Actual = QApplication::focusWidget(); Actual && Focus->isAncestorOf(Actual)) Focus = Actual;
        for (auto* W = Focus; W; W = W->parentWidget()) {
            if (qobject_cast<QLineEdit*>(W) || qobject_cast<QTextEdit*>(W) || qobject_cast<QPlainTextEdit*>(W)
                || qobject_cast<QAbstractSpinBox*>(W) || qobject_cast<QComboBox*>(W)) return {};
            if (W->isWindow()) break;
        }
        return Keys.value(QKeySequence(Key.keyCombination()).toString(QKeySequence::PortableText)).toString();
    }

    inline bool Allows(const QJsonObject& Keys, const QString& Id)
    {
        if (Id.isEmpty()) return false;
        for (const auto Value : Keys) if (Value == Id) return true;
        return false;
    }
}
