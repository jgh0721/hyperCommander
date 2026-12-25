#pragma once

/// 고유 라이브러리
#include "UniqueLibs/recycle/recycleView.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPointer>
#include <QWidget>
#include <functional>
#include <optional>

class QLabel;
class QMenu;
class QVBoxLayout;
namespace fm::ui { class Banner; class Button; class SegmentedControl; }

namespace hc::ui {

// 안내 한 줄과 거기서 할 수 있는 일. 명령은 문자열 ID 로 돌려준다.
struct RecycleNotice
{
    struct Action { QString id_, label_; QChar key_; bool primary_ = false, elevation_ = false; };
    enum class Tone { Info, Warning, Danger, Done };
    QString id_;                            // 같은 ID 면 다시 만들지 않는다
    Tone tone_ = Tone::Info;
    QString text_, detail_;                 // 평문( 파일 이름이 들어간다 )
    std::vector<Action> actions_;
    bool closable_ = false;
    bool operator==(const RecycleNotice& Other) const
    { return id_ == Other.id_ && text_ == Other.text_ && detail_ == Other.detail_ && actions_.size() == Other.actions_.size(); }
};

// 경로 줄 아래의 휴지통 줄( 복원 · 모두 복원 · 비우기 · 범위 · 더 보기 )과 안내. 일반 폴더에서는 결과 안내만 보인다.
class RecycleBar final : public QWidget
{
    Q_OBJECT
public:
    struct State
    {
        hc::recycle::PanelView::Kind kind_ = hc::recycle::PanelView::Kind::None;
        bool active_ = true;                // 접근 키는 활성 패널의 것만 듣는다
        int items_ = 0, selected_ = 0;
        bool operator==(const State&) const = default;
    };
    explicit RecycleBar(QWidget* Parent = nullptr);
    void SetState(const State& Value);
    // 보기가 바뀌기 전까지 남는 안내.
    void SetStanding(std::vector<RecycleNotice> Notices);
    // 작업 결과나 막은 이유. 닫거나 다른 곳으로 옮기면 사라진다.
    void ShowResult(RecycleNotice Notice);
    void ClearResult();
    // 위의 도구 줄 · 경로 줄과 좌우 끝을 맞춘다.
    void SetInset(int Left, int Right);
    const std::optional<RecycleNotice>& Result() const { return result_; }

signals:
    void commandRequested(const QString& Id);

protected:
    void resizeEvent(QResizeEvent* Event) override;
    void changeEvent(QEvent* Event) override;

private:
    struct Entry { fm::ui::Button* button_ = nullptr; QString id_, label_; QChar key_; };
    fm::ui::Button* add(const QString& Id, const QString& Label, QChar Key);
    void refresh();
    void fit();
    void applyMetrics();
    void fillMenu(QMenu* Menu);
    void rebuildNotices();
    QString caption(const QString& Label, QChar Key) const;

    State state_;
    QWidget* row_ = nullptr;
    QVBoxLayout* layout_ = nullptr;
    std::vector<Entry> entries_;
    fm::ui::SegmentedControl* scope_ = nullptr;
    fm::ui::Button* more_ = nullptr;
    std::vector<RecycleNotice> standing_;
    std::optional<RecycleNotice> result_;
    std::vector<QPointer<QWidget>> banners_;
    int left_ = 0, right_ = 0;
};

// 목록 자리를 덮는 빈 화면: 비어 있는 휴지통, 관리자 권한이 필요한 휴지통.
class RecyclePage final : public QWidget
{
    Q_OBJECT
public:
    explicit RecyclePage(QWidget* Parent = nullptr);
    struct Content
    {
        QString id_, title_, detail_, note_;
        std::vector<RecycleNotice::Action> actions_;
        bool locked_ = false;
    };
    void SetContent(const Content& Value, bool Active);

signals:
    void commandRequested(const QString& Id);

protected:
    void paintEvent(QPaintEvent* Event) override;

private:
    void applyColors();
    QString id_;
    bool active_ = false, locked_ = false;
    QLabel* icon_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* detail_ = nullptr;
    QLabel* note_ = nullptr;
    QWidget* actions_ = nullptr;
};

} // namespace hc::ui
