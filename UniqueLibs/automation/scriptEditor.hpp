#pragma once

/// 모듈
#include "luaLanguageService.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

class ScintillaQtDirectBackend;
class QLabel;
class QLineEdit;
class QTimer;
class QFrame;

namespace hc::automation
{
    class ScriptEditor final : public QWidget
    {
        Q_OBJECT
    public:
        explicit ScriptEditor(QWidget* Parent);
        QString Text() const;
        void SetText(const QString& Text);
        void ReplaceText(const QString& Text);
        void SetProfile(const QString& Name);
        void SetReadOnly(bool ReadOnly);
        void SetFields(QStringList Fields) { fields_=std::move(Fields); }
        void SetCursor(int Position);
        void Check();
        void Find();
        void Fold(bool Contract);
        void Help();
        void Complete();
        void ShowProblem(int Index, bool Fix=false);
        QLabel* LanguageBadge() const;
        const QList<Problem>& Problems() const { return problems_; }
        QString Position() const;
    signals:
        void Edited();
        void Checked();
        void Moved();
        void Documentation(const QString& Signature,const QString& Body);
    private:
        bool eventFilter(QObject* Watched, QEvent* Event) override;
        int cursor() const;
        QPoint anchor(int At=-1) const;
        void showCard(int At,int ProblemIndex=-1);
        void showTip();
        void showHelp(const QString& Name);
        void theme();
        void hidePopups();
        void search(bool Forward);
        void insert(const QString& Text);
        LuaLanguageService language_;
        ScintillaQtDirectBackend* engine_;
        document::CompletionPopupWidget* completion_;
        QFrame* tip_;
        QLabel *heading_, *hint_, *fix_;
        int issue_=-1;
        QTimer* debounce_;
        QWidget* finder_;
        QLineEdit* pattern_;
        QList<Problem> problems_;
        QString profile_, prefix_, owner_;
        QStringList fields_;
        bool composing_ = false;
    };
}
