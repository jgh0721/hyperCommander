#pragma once
#include <QAbstractButton>
#include <QComboBox>
#include <QWidget>
#include <functional>
class QLabel;
class QMenu;
namespace fm::ui
{
    class Menu;
}
namespace hc::video
{
    inline constexpr int PipCornerRadius = 8;
    void BindVideoStyle(QObject *Owner, const std::function<void()> &Apply);
    void BindVideoFont(QWidget *Widget, int Px, QFont::Weight Weight = QFont::Normal);
    QLabel *VideoSecondaryLabel(const QString &Text = {});
    bool EndsWithConsonant(const QString &Name);
    void VideoGlyph(QPainter &Painter, const QString &Key, QRectF Rect, QColor Ink);
    QIcon VideoGlyphIcon(const QString &Key, QColor Ink, QColor Active = {});
    void VideoShadow(QPainter &P, QRectF Panel, int Radius, bool Dark);
    QColor VideoHover(const QWidget *Widget);
    fm::ui::Menu *CreateVideoMenu(QWidget *Parent, int Width, bool Dark = false);
    void SetVideoIcon(QAction *Action, const QString &Key);
    QPoint VideoMenuOrigin(QMenu *Menu, QWidget *Button, bool Right);
    class VideoChoice : public QComboBox
    {
      protected:
        void paintEvent(QPaintEvent *) override;
    };
    class VideoButton final : public QAbstractButton
    {
      public:
        VideoButton(QString Icon, QString Label, int Size, bool Overlay, QWidget *Parent);
        void SetLabel(const QString &Name);
        QSize sizeHint() const override { return size(); }
        QString iconKey_;
        bool overlay_;

      protected:
        void paintEvent(QPaintEvent *) override;
    };
    class VideoOverlay final : public QWidget
    {
      public:
        VideoOverlay(QWidget *Parent, bool Full, bool Pip);
        QString title_, chapter_, osd_;
        bool osdBelowTitle_ = false;
        bool full_, pip_, big_ = false, controls_ = false, dim_ = false;

      protected:
        void paintEvent(QPaintEvent *) override;
    };
} // namespace hc::video
