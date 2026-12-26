#include "stdafx.h"
#include "imageExportPicker.hpp"
/// 모듈
#include "UniqueLibs/qtDialogFrame.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "imageAsync.hpp"
#include "imageBook.hpp"
#include "imageExport.hpp"
#include "imageResampler.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StyleProps.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::document
{
    namespace
    {
        constexpr double Grip = 8, MinimumSide = 8;
        constexpr QSize Thumbnail{96, 128};
        constexpr int LoadedRole = Qt::UserRole + 1;
    }
    ImageSceneSelector::ImageSceneSelector(ImageQualityTarget* Target, int Scale, const QString& ScaleName)
        : QWidget(Target->SceneViewport()), target_(Target), scale_(Scale), scaleName_(ScaleName)
    {
        setObjectName("imageSceneSelector");
        setAccessibleName(tr("장면 고르기"));
        setAccessibleDescription(tr("끌어서 저장할 부분을 고릅니다. 방향키로 옮기고 Enter로 확인, Esc로 취소합니다."));
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        parentWidget()->installEventFilter(this);
        bar_ = new QWidget(this);
        bar_->setObjectName("imageSceneBar");
        bar_->setAutoFillBackground(true);
        bar_->setCursor(Qt::ArrowCursor);
        auto* Row = new QHBoxLayout(bar_);
        Row->setContentsMargins(12, 6, 6, 6);
        Row->setSpacing(8);
        size_ = new QLabel(bar_);
        size_->setObjectName("imageScene.size");
        Row->addWidget(size_);
        auto* Cancel = new QPushButton(tr("취소"), bar_);
        Cancel->setObjectName("imageScene.cancel");
        accept_ = new QPushButton(tr("이 장면 변환…"), bar_);
        accept_->setObjectName("imageScene.accept");
        fm::style::setButtonRole(accept_, fm::style::ButtonRole::Primary);
        for (auto* Button : {Cancel, accept_}) { fm::style::setSmall(Button); Button->setFocusPolicy(Qt::TabFocus); Row->addWidget(Button); }
        connect(Cancel, &QPushButton::clicked, this, &ImageSceneSelector::Cancelled);
        connect(accept_, &QPushButton::clicked, this, &ImageSceneSelector::Accepted);
        // 가장자리 너머로 끌고 있는 동안 화면을 따라 내린다.
        scroll_.setInterval(30);
        connect(&scroll_, &QTimer::timeout, this, [this] {
            const auto Position = QPointF(mapFromGlobal(QCursor::pos()));
            const double Over = Position.y() < 0 ? Position.y() : Position.y() > height() ? Position.y() - height() : 0;
            if (!dragging_ || Over == 0) { scroll_.stop(); return; }
            target_->ScrollScene(std::clamp(Over, -60., 60.));
            drag(Position);
        });
        setGeometry(parentWidget()->rect());
        selectVisible();
        show();
        raise();
        setFocus();
    }
    QRectF ImageSceneSelector::bounds() const
    {
        // 놓을 수 있는 자리: 화면에 보이는 그림들. 이미 고른 영역은 화면 밖에 있어도 지킨다.
        QRectF Result;
        for (const auto& Slice : target_->SceneSlices(QRectF(rect()).translated(target_->SceneOrigin()) | scene_)) Result |= Slice.shown_;
        return Result;
    }
    void ImageSceneSelector::selectVisible()
    {
        QRectF Visible;
        for (const auto& Slice : target_->SceneSlices(QRectF(rect()).translated(target_->SceneOrigin()))) Visible |= Slice.shown_;
        SetScene(Visible);
        automatic_ = true;
    }
    void ImageSceneSelector::SetScene(const QRectF& Scene) { scene_ = Scene; automatic_ = false; refresh(); }
    void ImageSceneSelector::refresh()
    {
        QList<ImageScenePart> Parts;
        for (const auto& Slice : Slices()) Parts.append({{}, Slice.source_, Slice.shown_});
        const auto Size = ImageSceneSize(Parts);
        const auto Text = [](QSize Value) { return QStringLiteral("%1 × %2").arg(Value.width()).arg(Value.height()); };
        size_->setText(Size.isEmpty() ? tr("그림 위에서 끌어 고르십시오") : scale_ > 1
            ? tr("원본 %1 → AI %2배 %3").arg(Text(Size)).arg(scale_).arg(Text(Size * scale_)) : tr("원본 %1").arg(Text(Size)));
        accept_->setEnabled(!Size.isEmpty());
        bar_->adjustSize();
        // 그림 위쪽을 가리지 않게, 자리가 있으면 고른 영역 바깥에 둔다.
        const auto Area = shown();
        const int X = std::clamp(int(Area.center().x()) - bar_->width() / 2, 8, std::max(8, width() - bar_->width() - 8));
        int Y = int(Area.bottom()) + 10;
        if (Y + bar_->height() > height() - 8) Y = int(Area.top()) - bar_->height() - 10;
        if (Y < 8) Y = height() - bar_->height() - 12;
        bar_->move(X, Y);
        update();
    }
    QPoint ImageSceneSelector::handleAt(const QPointF& Position) const
    {
        const auto Area = shown();
        if (!Area.adjusted(-Grip, -Grip, Grip, Grip).contains(Position)) return {2, 2};
        const auto Side = [](double At, double Low, double High) {
            const double Reach = std::min(Grip, (High - Low) / 3);
            return At <= Low + Reach ? -1 : At >= High - Reach ? 1 : 0;
        };
        return {Side(Position.x(), Area.left(), Area.right()), Side(Position.y(), Area.top(), Area.bottom())};
    }
    void ImageSceneSelector::drag(const QPointF& Position)
    {
        const auto At = Position + target_->SceneOrigin();
        const auto Moved = At - pressed_;
        const auto Limit = bounds();
        auto Next = before_;
        if (handle_ == QPoint(2, 2)) Next = QRectF(pressed_, At).normalized().intersected(Limit);
        else if (handle_.isNull()) {
            Next.translate(Moved);
            Next.moveLeft(std::clamp(Next.left(), Limit.left(), std::max(Limit.left(), Limit.right() - Next.width())));
            Next.moveTop(std::clamp(Next.top(), Limit.top(), std::max(Limit.top(), Limit.bottom() - Next.height())));
        } else {
            if (handle_.x() < 0) Next.setLeft(std::clamp(Next.left() + Moved.x(), Limit.left(), Next.right() - MinimumSide));
            if (handle_.x() > 0) Next.setRight(std::clamp(Next.right() + Moved.x(), Next.left() + MinimumSide, Limit.right()));
            if (handle_.y() < 0) Next.setTop(std::clamp(Next.top() + Moved.y(), Limit.top(), Next.bottom() - MinimumSide));
            if (handle_.y() > 0) Next.setBottom(std::clamp(Next.bottom() + Moved.y(), Next.top() + MinimumSide, Limit.bottom()));
        }
        SetScene(Next);
    }
    void ImageSceneSelector::mousePressEvent(QMouseEvent* Event)
    {
        if (Event->button() != Qt::LeftButton) return;
        setFocus();
        handle_ = handleAt(Event->position());
        // 아직 고르지 않았거나 고른 영역이 화면을 다 덮으면 바깥이 없다. 가장자리가 아니면 새로 그린다.
        if (handle_.isNull()) {
            const auto Visible = QRectF(rect()).translated(target_->SceneOrigin()).intersected(bounds());
            if (automatic_ || scene_.adjusted(-1, -1, 1, 1).contains(Visible)) handle_ = {2, 2};
        }
        pressed_ = Event->position() + target_->SceneOrigin();
        before_ = scene_;
        dragging_ = true;
    }
    void ImageSceneSelector::mouseMoveEvent(QMouseEvent* Event)
    {
        if (dragging_) {
            drag(Event->position());
            if ((Event->position().y() < 0 || Event->position().y() > height()) && !scroll_.isActive()) scroll_.start();
            return;
        }
        const auto Handle = handleAt(Event->position());
        setCursor(Handle == QPoint(2, 2) ? Qt::CrossCursor : Handle.isNull() ? Qt::SizeAllCursor : !Handle.y() ? Qt::SizeHorCursor : !Handle.x() ? Qt::SizeVerCursor
            : Handle.x() == Handle.y() ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
    }
    void ImageSceneSelector::mouseReleaseEvent(QMouseEvent* Event)
    {
        if (Event->button() != Qt::LeftButton || !dragging_) return;
        dragging_ = false;
        scroll_.stop();
        // 한 번 누르기만 했거나 너무 작게 끌었으면 이전 영역을 지킨다.
        if (scene_.width() < MinimumSide || scene_.height() < MinimumSide) SetScene(before_);
    }
    void ImageSceneSelector::mouseDoubleClickEvent(QMouseEvent* Event) { if (Event->button() == Qt::LeftButton && accept_->isEnabled()) emit Accepted(); }
    void ImageSceneSelector::wheelEvent(QWheelEvent* Event)
    {
        target_->ScrollScene(-Event->angleDelta().y() / 120. * 90);
        // 고르기 전에는 보이는 부분을 따라가고, 고른 뒤에는 그 자리를 지킨다.
        if (automatic_) selectVisible();
        else refresh();
        Event->accept();
    }
    void ImageSceneSelector::keyPressEvent(QKeyEvent* Event)
    {
        const auto Key = Event->key();
        if (Key == Qt::Key_Escape) { emit Cancelled(); return; }
        if ((Key == Qt::Key_Return || Key == Qt::Key_Enter) && accept_->isEnabled()) { emit Accepted(); return; }
        const QPointF Way(Key == Qt::Key_Right ? 1 : Key == Qt::Key_Left ? -1 : 0, Key == Qt::Key_Down ? 1 : Key == Qt::Key_Up ? -1 : 0);
        const auto Parts = Slices();
        if (Way.isNull() || Parts.isEmpty()) { QWidget::keyPressEvent(Event); return; }
        // 원본 한 화소만큼. Shift 는 오른쪽 아래 모서리를 옮긴다.
        const double Step = Parts.front().shown_.width() / std::max(1, Parts.front().source_.width());
        const auto Limit = bounds();
        auto Next = scene_;
        if (Event->modifiers() & Qt::ShiftModifier) {
            Next.setRight(std::clamp(Next.right() + Way.x() * Step, Next.left() + MinimumSide, Limit.right()));
            Next.setBottom(std::clamp(Next.bottom() + Way.y() * Step, Next.top() + MinimumSide, Limit.bottom()));
        } else {
            Next.translate(Way * Step);
            if (Next.left() < Limit.left() || Next.right() > Limit.right() || Next.top() < Limit.top() || Next.bottom() > Limit.bottom()) return;
        }
        SetScene(Next);
    }
    bool ImageSceneSelector::event(QEvent* Event)
    {
        if (Event->type() == QEvent::ShortcutOverride) {
            // 고르는 동안에는 창의 단축키( Esc 로 닫기 · 방향키로 넘기기 )보다 먼저 받는다.
            const auto Key = static_cast<QKeyEvent*>(Event)->key();
            if (QList<int>{Qt::Key_Escape, Qt::Key_Return, Qt::Key_Enter, Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down}.contains(Key)) { Event->accept(); return true; }
        }
        return QWidget::event(Event);
    }
    bool ImageSceneSelector::eventFilter(QObject* Watched, QEvent* Event)
    {
        // 창 크기가 바뀌면 그림의 배율도 바뀐다. 보이는 부분에서 다시 시작한다.
        if (Watched == parentWidget() && Event->type() == QEvent::Resize) {
            setGeometry(parentWidget()->rect());
            QTimer::singleShot(0, this, [this] { selectVisible(); });
        }
        return QWidget::eventFilter(Watched, Event);
    }
    void ImageSceneSelector::paintEvent(QPaintEvent*)
    {
        QPainter Painter(this);
        const auto Area = shown();
        QPainterPath Outside;
        Outside.addRect(rect());
        Outside.addRect(Area);
        Painter.fillPath(Outside, QColor(0, 0, 0, 115));
        Painter.setPen(QPen(Qt::white, 1));
        Painter.drawRect(Area.adjusted(-1.5, -1.5, 1.5, 1.5));
        Painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
        Painter.drawRect(Area);
        Painter.setPen(QPen(Qt::white, 1));
        Painter.setBrush(palette().color(QPalette::Highlight));
        for (const double X : {Area.left(), Area.center().x(), Area.right()})
            for (const double Y : {Area.top(), Area.center().y(), Area.bottom()})
                if (QPointF(X, Y) != Area.center()) Painter.drawRect(QRectF(X - 4, Y - 4, 8, 8));
    }

    // 눌러서 켜고 끄고, Shift 를 누른 채 누르면 사이를 함께 고른다.
    class ImagePagePicker::List final : public QListWidget
    {
    public:
        using QListWidget::QListWidget;
        int anchor_ = 0;
    protected:
        void mousePressEvent(QMouseEvent* Event) override
        {
            const auto* Item = itemAt(Event->position().toPoint());
            if (Event->button() == Qt::LeftButton && Item) {
                const int At = row(Item);
                if (Event->modifiers() & Qt::ShiftModifier) {
                    QItemSelection Range(model()->index(std::min(anchor_, At), 0), model()->index(std::max(anchor_, At), 0));
                    selectionModel()->select(Range, QItemSelectionModel::Select);
                    selectionModel()->setCurrentIndex(model()->index(At, 0), QItemSelectionModel::NoUpdate);
                    return;
                }
                anchor_ = At;
            }
            QListWidget::mousePressEvent(Event);
        }
    };
    ImagePagePicker::ImagePagePicker(std::shared_ptr<ImageBook> Book, const QList<int>& Selected, int Current, bool Files, QWidget* Parent)
        : QDialog(Parent), book_(std::move(Book)), files_(Files)
    {
        setObjectName("imagePagePicker");
        setWindowTitle(Files ? tr("파일 고르기") : tr("쪽 고르기"));
        auto* Layout = new QVBoxLayout(this);
        auto* Top = new QHBoxLayout;
        const auto Button = [&](const QString& Name, const QString& Text, std::function<void()> Run) {
            auto* Item = new QPushButton(Text, this);
            Item->setObjectName(Name);
            Item->setAutoDefault(false);
            fm::style::setSmall(Item);
            connect(Item, &QPushButton::clicked, this, std::move(Run));
            Top->addWidget(Item);
        };
        Button("imagePages.all", tr("모두"), [this] { list_->selectAll(); });
        Button("imagePages.none", tr("모두 해제"), [this] { list_->clearSelection(); });
        Button("imagePages.current", Files ? tr("지금 이미지만") : tr("지금 쪽만"), [this, Current] { select({Current}); });
        Top->addStretch();
        range_ = new QLineEdit(this);
        range_->setObjectName("imagePages.range");
        range_->setAccessibleName(tr("번호로 고르기"));
        range_->setPlaceholderText(tr("3-8, 12"));
        range_->setFixedWidth(180);
        Top->addWidget(range_);
        count_ = new QLabel(this);
        count_->setObjectName("imagePages.count");
        count_->setMinimumWidth(80);
        Top->addWidget(count_);
        Layout->addLayout(Top);
        list_ = new List(this);
        list_->setObjectName("imagePages.list");
        list_->setAccessibleName(Files ? tr("이미지 파일") : tr("쪽"));
        list_->setViewMode(QListView::IconMode);
        list_->setSelectionMode(QAbstractItemView::MultiSelection);
        list_->setResizeMode(QListView::Adjust);
        list_->setMovement(QListView::Static);
        list_->setUniformItemSizes(true);
        list_->setIconSize(Thumbnail);
        list_->setGridSize({Thumbnail.width() + 24, Thumbnail.height() + 36});
        list_->setTextElideMode(Qt::ElideMiddle);
        list_->setMinimumSize(640, 420);
        QPixmap Empty(Thumbnail * devicePixelRatioF());
        Empty.setDevicePixelRatio(devicePixelRatioF());
        Empty.fill(palette().color(QPalette::AlternateBase));
        const QIcon Waiting(Empty);
        for (int Page = 0; Page < book_->pages_.size(); ++Page) {
            const auto Name = book_->pages_[Page].name_;
            auto* Item = new QListWidgetItem(Waiting, Files ? QFileInfo(Name).fileName() : QString::number(Page + 1), list_);
            Item->setToolTip(QStringLiteral("%1. %2").arg(Page + 1).arg(Name));
        }
        Layout->addWidget(list_, 1);
        auto* Buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        accept_ = Buttons->button(QDialogButtonBox::Ok);
        accept_->setText(tr("확인(&O)"));
        Buttons->button(QDialogButtonBox::Cancel)->setText(tr("취소(&C)"));
        connect(Buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(Buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        Layout->addWidget(Buttons);
        hc::ui::ApplyDialogFrame(this, Buttons, {{}, tr("작은 그림을 눌러 고릅니다. Shift를 누른 채 누르면 사이도 함께 고릅니다."), fm::ui::glyph::Image});
        connect(list_, &QListWidget::itemSelectionChanged, this, &ImagePagePicker::changed);
        connect(range_, &QLineEdit::textEdited, this, [this](const QString& Text) {
            const auto Pages = ParseImagePages(Text, list_->count());
            if (Pages.isEmpty()) { count_->setText(Text.trimmed().isEmpty() ? QString() : tr("읽을 수 없는 번호")); accept_->setEnabled(false); return; }
            syncing_ = true; // 쓰고 있는 글은 그대로 둔다.
            select(Pages);
            changed();
            syncing_ = false;
        });
        load_.setSingleShot(true);
        load_.setInterval(60);
        connect(&load_, &QTimer::timeout, this, &ImagePagePicker::loadThumbnails);
        connect(list_->verticalScrollBar(), &QScrollBar::valueChanged, &load_, qOverload<>(&QTimer::start));
        select(Selected);
        changed();
        QTimer::singleShot(0, this, [this, First = Selected.isEmpty() ? Current : Selected.front()] {
            list_->anchor_ = First;
            if (auto* Item = list_->item(First)) list_->scrollToItem(Item, QAbstractItemView::PositionAtCenter);
            loadThumbnails();
        });
    }
    ImagePagePicker::~ImagePagePicker() { stop_->request_stop(); }
    QList<int> ImagePagePicker::Pages() const
    {
        QList<int> Result;
        for (const auto& Index : list_->selectionModel()->selectedIndexes()) Result.append(Index.row());
        std::sort(Result.begin(), Result.end());
        return Result;
    }
    void ImagePagePicker::select(const QList<int>& Pages)
    {
        QItemSelection Rows;
        for (const int Page : Pages) if (Page >= 0 && Page < list_->count()) Rows.select(list_->model()->index(Page, 0), list_->model()->index(Page, 0));
        list_->selectionModel()->select(Rows, QItemSelectionModel::ClearAndSelect);
    }
    void ImagePagePicker::changed()
    {
        const auto Chosen = Pages();
        if (!syncing_) range_->setText(FormatImagePages(Chosen));
        count_->setText((files_ ? tr("%1개 고름") : tr("%1쪽 고름")).arg(Chosen.size()));
        accept_->setEnabled(!Chosen.isEmpty());
    }
    void ImagePagePicker::loadThumbnails()
    {
        if (loading_) return;
        // 보이는 것부터 한 장씩. 창을 닫으면 멈춘다.
        int Next = -1;
        const auto View = list_->viewport()->rect().adjusted(0, -Thumbnail.height(), 0, Thumbnail.height());
        for (int Row = 0; Row < list_->count() && Next < 0; ++Row)
            if (!loaded_.contains(Row) && View.intersects(list_->visualItemRect(list_->item(Row)))) Next = Row;
        if (Next < 0) return;
        loading_ = true;
        loaded_.insert(Next);
        auto* Watcher = new QFutureWatcher<QImage>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Next] {
            const auto Image = Watcher->result();
            DeleteCompletedImageWork(Watcher);
            loading_ = false;
            if (auto* Item = list_->item(Next); Item && !Image.isNull()) {
                QPixmap Frame(Thumbnail * devicePixelRatioF());
                Frame.fill(Qt::transparent);
                QPainter(&Frame).drawImage((Frame.width() - Image.width()) / 2, (Frame.height() - Image.height()) / 2, Image);
                Frame.setDevicePixelRatio(devicePixelRatioF());
                Item->setIcon(QIcon(Frame));
            }
            loadThumbnails();
        });
        Watcher->setFuture(QtConcurrent::run(ImageWorkerPool().get(), [Book = book_, Next, Stop = stop_, Bounds = (QSizeF(Thumbnail) * devicePixelRatioF()).toSize()] {
            storage::OperationContext Context;
            Context.stopToken_ = Stop->get_token();
            const auto Read = ReadImagePage(Book, Next, Context, {}, {}, Bounds);
            return Read.HasValue() && !Read.Value().image_.isNull() ? Read.Value().image_.scaled(Bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation) : QImage();
        }));
    }
}
