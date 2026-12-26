#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QPointer>
#include <QWidget>
#include <memory>
#include <stop_token>
#include "imageQuality.hpp"

namespace hc::document
{
    struct ImageBook;
    // 그림 위에서 저장할 장면을 끌어 고른다. 영역은 내용 좌표로 가지고 있어 스크롤해도 그림에 붙어 있다.
    class ImageSceneSelector final : public QWidget
    {
        Q_OBJECT
    public:
        ImageSceneSelector(ImageQualityTarget* Target, int Scale, const QString& ScaleName);
        QList<ImageSceneSlice> Slices() const { return target_->SceneSlices(scene_); }
        QRectF Scene() const { return scene_; }
        void SetScene(const QRectF& Scene);
    signals:
        void Accepted();
        void Cancelled();
    protected:
        bool event(QEvent* Event) override;
        void paintEvent(QPaintEvent* Event) override;
        void mousePressEvent(QMouseEvent* Event) override;
        void mouseMoveEvent(QMouseEvent* Event) override;
        void mouseReleaseEvent(QMouseEvent* Event) override;
        void mouseDoubleClickEvent(QMouseEvent* Event) override;
        void wheelEvent(QWheelEvent* Event) override;
        void keyPressEvent(QKeyEvent* Event) override;
        bool eventFilter(QObject* Watched, QEvent* Event) override;
    private:
        QRectF shown() const { return scene_.translated(-target_->SceneOrigin()); }
        // 가로 -1 왼쪽 · 1 오른쪽, 세로 -1 위 · 1 아래. 안쪽은 { 0, 0 }, 바깥은 { 2, 2 }.
        QPoint handleAt(const QPointF& Position) const;
        QRectF bounds() const;
        void selectVisible();
        void drag(const QPointF& Position);
        void refresh();
        ImageQualityTarget* target_;
        int scale_;
        QString scaleName_;
        QRectF scene_, before_;
        QPointF pressed_;
        QPoint handle_;
        bool dragging_ = false;
        bool automatic_ = false; // 아직 고르지 않아 보이는 부분 전체를 잡아 둔 상태
        QTimer scroll_;
        QWidget* bar_;
        QLabel* size_;
        QPushButton* accept_;
    };
    // 작은 그림 목록에서 저장할 쪽을 고른다. 번호 칸과 목록이 서로 따라간다.
    class ImagePagePicker final : public QDialog
    {
        Q_OBJECT
    public:
        ImagePagePicker(std::shared_ptr<ImageBook> Book, const QList<int>& Selected, int Current, bool Files, QWidget* Parent);
        ~ImagePagePicker() override;
        QList<int> Pages() const;
    private:
        class List;
        void select(const QList<int>& Pages);
        void changed();
        void loadThumbnails();
        std::shared_ptr<ImageBook> book_;
        List* list_;
        QLineEdit* range_;
        QLabel* count_;
        QPushButton* accept_;
        std::shared_ptr<std::stop_source> stop_ = std::make_shared<std::stop_source>();
        QTimer load_;
        QSet<int> loaded_;
        bool loading_ = false, syncing_ = false, files_ = false;
    };
}
