#pragma once
#include <QObject>
#include <functional>
#include <optional>
#include <QHash>
#include <QPoint>
#include <QStringList>
#include <QList>
#include <QPointer>
#include <QTimer>
#include <QRect>
#include <QJsonObject>
class QWidget;
class QAction;
class QHBoxLayout;
class QLabel;
class QMenu;
class QToolButton;
namespace hc::document
{
class ImageReadingView;
class ImageReadingNavigator;
class ImageFullscreen final : public QObject
{
    Q_OBJECT
  public:
    // 만화·이미지가 아닌 문서의 막대 단추 하나.
    struct Tool
    {
        QString icon_, text_;
        bool labelled_ = false;
        std::function<void()> run_;
        std::optional<bool> checked_;
        QMenu *menu_ = nullptr;
        // 단추 무리 사이의 세로줄. 다른 값은 쓰지 않는다.
        bool separator_ = false;
    };
    struct Surface
    {
        QString title_, detail_;
        QList<Tool> tools_;
        // 문서를 다른 프로세스의 창이 그린다. 막대는 그 위에 뜨는 창이어야 하고 마우스는 직접 살펴야 한다.
        bool floating_ = false;
        // 줄·열, 읽은 위치를 보여 주는 상태 줄은 남긴다.
        bool status_ = false;
    };
    // 이미지가 아닌 문서면 값을 돌려준다.
    void SetSurface(std::function<std::optional<Surface>()> Surface);
    // 이미지 한 장의 아래 줄. 빈 글이면 상태 표시줄의 칸을 그대로 잇는다.
    void SetCaption(std::function<QString()> Caption)
    {
        caption_ = std::move(Caption);
    }
    // 파일 관리자 안의 미리 보기. 창은 파일 관리자가 넓히고, 여기서는 둘레를 숨기고 막대를 보인다.
    // 들어가고 나오는 요청은 HostRequested 로 알리고 파일 관리자가 정한 대로 이 함수를 부른다.
    void SetHosted(bool Active, const QString &Key);
    // 찾기처럼 잠깐 다시 나온 도구 줄을 숨긴다. 숨길 것이 있었으면 true.
    bool HideRevealed();
    explicit ImageFullscreen(QWidget *Workspace, std::function<ImageReadingView *()> Reader = {}, std::function<void(int)> Navigate = {});
    // Refreshes the capsule (book · image name, reading tools) and the status line on the next turn.
    void UpdateStatus();
    ~ImageFullscreen() override;
    void Toggle();
    void Enter(bool ImageControls = true);
    void Leave();
    bool Active() const
    {
        return active_;
    }
    void Restore();
    // active · toolbar (top capsule) · status (status line) · navigator · tools (shared action names) · cursorHidden
    QJsonObject State() const;

  signals:
    void ActiveChanged(bool Active);
    void HostRequested(bool Enter);

  protected:
    bool eventFilter(QObject *, QEvent *) override;

  private:
    void reveal(bool Top, bool Bottom);
    void timeout();
    void save();
    void begin();
    void end();
    void moved(const QPoint &Position);
    bool foreground() const;
    void setFloating(bool On);
    void syncSurfaceTools(const QList<Tool> &Tools);
    std::optional<Surface> surface() const;
    void bind();
    void unbind();
    void schedule();
    void refresh();
    void syncTools(int Mode);
    void place();
    ImageReadingView *reader() const;
    ImageReadingNavigator *navigator() const;
    bool navigated() const;
    QToolButton *firstButton() const;
    QWidget *workspace_;
    std::function<ImageReadingView *()> reader_;
    std::function<void(int)> navigate_;
    std::function<std::optional<Surface>()> surface_;
    std::function<QString()> caption_;
    bool hosted_ = false, floating_ = false;
    QTimer follow_;
    QPoint cursor_;
    QStringList surfaceTools_;
    QPointer<QWidget> parent_;
    Qt::WindowFlags flags_;
    QRect normal_;
    bool active_ = false, maximized_ = false, restored_ = false, pinTop_ = false, pinBottom_ = false,
         hideCursor_ = true, remember_ = true, tracked_ = false, queued_ = false;
    bool imageControls_ = true;
    QList<QPointer<QWidget>> hidden_;
    QWidget *top_, *name_, *leading_, *stepLine_, *trailing_;
    QLabel *book_, *item_, *bottom_, *hint_;
    // Names the way out for two seconds after the host made the preview full screen.
    QTimer hintTimer_;
    QHBoxLayout *tools_;
    QToolButton *previous_, *next_, *more_, *exit_;
    QMenu *display_;
    QAction *pinTopAction_, *pinBottomAction_, *cursorAction_, *rememberAction_;
    QList<QPointer<QAction>> toolActions_;
    QList<QPointer<QToolButton>> toolButtons_;
    QList<QPointer<QWidget>> dividers_;
    QHash<QString, QPointer<QAction>> shared_;
    QPointer<ImageReadingView> bound_;
    QList<QMetaObject::Connection> bindings_;
    QTimer idle_, edge_;
    int edgeSide_ = 0;
};
} // namespace hc::document
