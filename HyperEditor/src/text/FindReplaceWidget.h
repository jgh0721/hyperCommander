#pragma once

#include <QWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QLabel>
#include <QMenu>
#include <QAction>
#include <QSet>
#include <QPair>

class QBoxLayout;
class QVariantAnimation;

/// 편집 영역 위에 띄우는 검색·치환 창
class FindReplaceWidget : public QWidget
{
    Q_OBJECT

public:
    explicit FindReplaceWidget(QWidget* parent = nullptr);

    void setReplaceMode(bool replace);
    bool isReplaceMode() const;

    QString searchText() const;
    void SetSearchText(const QString& Text);
    QString replaceText() const;

    bool isRegex() const {return regexAction_&&regexAction_->isChecked();}
    bool isCaseSensitive() const;
    bool isWholeWord() const;
    bool isSearchInSelection() const;
    bool isAutoScrollToFirst() const;

    void setSearchInSelectionEnabled(bool enabled);
    void setSearchInSelectionChecked(bool checked);
    void setMatchCount(int count, int ordinal = 0);
    // Shown in the place of the count while a search or replacement runs, with a button to stop it; empty ends it.
    void SetProgress(const QString& Status);
    // Says beside the count that only the shown beginning of the file was searched.
    void SetPartial(bool Partial);
    void Place(const QRect& Viewport, const QRect& Match);
    void SetResultActions(bool Current, bool Any, bool Writable);
    void setExcludedCount(int count);
    void focusSearchField();
    void setSelectionRange(qint64 startPos, qint64 endPos);
    qint64 selectionRangeStart() const { return m_selectionStart; }
    qint64 selectionRangeEnd() const { return m_selectionEnd; }

signals:
    void findNext();
    void findPrev();
    void findTextChanged(const QString& text);
    void replaceRequested();
    void replaceAllRequested();
    void excludeRequested();
    void closed();
    void geometryChanged();
    void restoreRequested();
    void optionsChanged();
    void CancelRequested();

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    QAction* regexAction_ = nullptr;
    void setupUi();
    void updatePlaceholderText();

    // ── 상단 행: 검색 ──
    QToolButton*  m_toggleBtn = nullptr;       // > 접기/펼치기
    QLineEdit*    m_searchEdit = nullptr;      // EditControl1
    QAction*      m_caseAction = nullptr;      // T1 대소문자 구분
    QAction*      m_wordAction = nullptr;      // T2 단어 일치
    QLabel*       m_countLabel = nullptr;      // 결과 X 개
    QLabel*       m_excludedCountLabel = nullptr; // 제외 X 개
    QToolButton* cancel_ = nullptr;
    QString count_, progress_;
    bool partial_ = false;
    void showCount();
    QToolButton*  m_prevBtn = nullptr;         // Btn1
    QToolButton*  m_nextBtn = nullptr;         // Btn2
    QToolButton*  m_filterBtn = nullptr;       // Btn3
    QToolButton*  m_menuBtn = nullptr;         // Btn4
    QToolButton*  m_closeBtn = nullptr;        // X 닫기

    // ── 하단 행: 치환 ──
    QWidget*      m_replaceRow = nullptr;
    QLineEdit*    m_replaceEdit = nullptr;     // EditControl2
    QPushButton*  m_replaceBtn = nullptr;      // Btn5 바꾸기
    QPushButton*  m_replaceAllBtn = nullptr;   // Btn6 모두 바꾸기
    QPushButton*  m_excludeBtn = nullptr;      // Btn7 제외

    // ── 필터/메뉴 ──
    QBoxLayout* searchRow_ = nullptr;
    QBoxLayout* replaceLayout_ = nullptr;
    QVariantAnimation* animation_ = nullptr;
    QAction* restoreAction_ = nullptr;
    bool compact_ = false;
    QAction*      m_searchInSelectionAction = nullptr;
    QMenu*        m_optionsMenu = nullptr;
    QAction*      m_autoScrollAction = nullptr;

    bool m_replaceMode = false;
    qint64 m_selectionStart = 0;
    qint64 m_selectionEnd = 0;
};



