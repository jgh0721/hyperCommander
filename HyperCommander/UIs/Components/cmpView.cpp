#include "stdafx.h"
#include "cmpView.hpp"
#include "fileRowSelection.hpp"
#ifdef HC_INSPECTOR_ENABLED
#include "HyperInspector/gridAdapter.hpp"
#endif
#include "columnMgr.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "startupTrace.hpp"
#include "UniqueLibs/columnAutoSelection.hpp"
#include "UniqueLibs/plugin/wfxMount.hpp"
#include "UniqueLibs/inputGate.hpp"
#include "commonLibs/view/listIconSize.hpp"
#include "commonLibs/columns/wideProfile.hpp"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include "UIs/dlgOpts.hpp"
#include "UniqueLibs/qtWorkspaceState.hpp"
#include "UniqueLibs/renameSelection.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/quickFindHighlight.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/fileRulePaint.hpp"

#include "builtInFsModel.hpp"
#include "cmnHCUtils.hpp"
#include "commandMgr.hpp"
#include "commandUiBridge.hpp"
#include "UniqueLibs/video/ui/videoPlayerWidget.hpp"
#include "UniqueLibs/video/ui/videoControls.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/remote/peerCommands.hpp"
#include <QScopedValueRollback>
#include "audio/audioSession.hpp"
#include "qtitanColumnAdapter.hpp"
#include "qtitanColumnAlignment.hpp"
#include "qtViewerHost.hpp"
#include "UniqueLibs/qtPluginHostSettings.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "Modules/mdlFileModel.hpp"
#include "UIs/cmpPanel.hpp"
#include "UIs/previewToolBar.hpp"
#include "UIs/itemSelectionController.hpp"

#include <QtitanGrid.h>
#include <QtnGridViewGraphics.h>
#include <QtnGridEditors.h>
#include <QScopeGuard>
#include <QDrag>
#include <QDragEnterEvent>
#include <QContextMenuEvent>
#include <QWidgetAction>
#include <fmstyle/Glyphs.h>
#include <QMimeData>
#include "UniqueLibs/fileDragMime.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/recycle/recycleView.hpp"
#include <QUrl>
#include <QLabel>
#include <QHelpEvent>
#include <QToolTip>
#include <QStyleOption>
#include <QLocale>
#include <limits>
#include <fmfilelist/ListPresentation.h>
#include <fmfilelist/ThumbnailView.h>
#include <fmfilelist/FileRoles.h>
#include "thumbnailModel.hpp"
#include "qtitanGrouping.hpp"
#include <fmstyle/StylePaint.h>
#include <fmfilelist/ThumbnailPainter.h>
#include <fmstyle/ThemeManager.h>

#include "QtitanMSVSDebug.h"

namespace {
using namespace fm::filelist;
using namespace fm::filelist::detail;
// OLE can replace QMimeData in the same process. Only export an opaque token,
// and keep the immutable provider snapshots alive for the nested drag loop.
struct RemoteDrag
{
    QByteArray token_;
    std::function<void()> removeSelection_;
    QStringList paths_;
    std::vector<hc::operations::OperationSource> sources_;
};
thread_local RemoteDrag* activeRemoteDrag = nullptr;
// 놓을 곳이 압축 파일 안의 폴더면 그 위치. FileDropDirectory가 돌려준 값이다.
std::optional<hc::storage::Locator> DropInside(const QString& Destination)
{
    if (!Destination.startsWith("hcl1")) return {};
    auto At = hc::storage::ParseLocator(Destination.toStdString());
    return At.HasValue() && At.Value().kind_ == hc::storage::LocatorKind::Archive ? std::optional(std::move(At.Value())) : std::nullopt;
}
// 압축 파일 자체의 위치. 끌어온 항목이 그 압축 파일이거나 그것이 든 폴더인지 볼 때 쓴다.
QString DropContainer(hc::storage::Locator At)
{
    if (!hc::remote::panel::IsPeer(At)) return QDir::fromNativeSeparators(QString::fromStdString(At.root_));
    At.nesting_.clear(); At.kind_ = hc::storage::LocatorKind::Plugin;
    return hc::remote::panel::Path(At);
}
QString DropText(const QString& Destination)
{
    const auto At = DropInside(Destination);
    if (!At) return hc::remote::panel::IsRemote(Destination) ? hc::remote::panel::Readable(Destination) : QDir::toNativeSeparators(Destination);
    if (hc::remote::panel::IsPeer(*At)) return hc::remote::panel::Label(*At, {}, true);
    auto Text = QString::fromStdString(At->root_);
    for (const auto& Hop : At->nesting_) if (const auto Entry = QString::fromStdString(Hop.entry_); Entry != "/") Text += Entry.startsWith('/') ? Entry : '/' + Entry;
    return QDir::toNativeSeparators(Text);
}
QString FilePanelDragToken(QWidget* View)
{
    QObject* Owner = View;
    for (auto* Parent = View; Parent; Parent = Parent->parentWidget())
        if (auto* Panel = qobject_cast<CmpPanel*>(Parent)) { Owner = Panel; break; }
    auto Token = Owner->property("hc.filePanelDragToken").toString();
    if (Token.isEmpty()) { Token = QUuid::createUuid().toString(QUuid::WithoutBraces); Owner->setProperty("hc.filePanelDragToken", Token); }
    return Token;
}
// Physical screen point for a widget-local point, measured through the
// top-level HWND. Asking the widget itself for winId() would make it native,
// and Qt then makes every ancestor and their siblings native as well: the
// whole panel tree gets HWNDs that each keep keyboard input to themselves.
bool NativeScreenPoint(const QWidget* Widget, const QPoint& Local, POINT& Position)
{
    const auto* Window = Widget->window();
    const auto InWindow = Widget->mapTo(Window, Local);
    const auto Scale = Window->devicePixelRatioF();
    Position = {qRound(InWindow.x() * Scale), qRound(InWindow.y() * Scale)};
    return ClientToScreen(reinterpret_cast<HWND>(Window->winId()), &Position);
}
bool ProductHasIcon(const QVariant& Value)
{
    return Value.metaType() == QMetaType::fromType<QPixmap>() ? !Value.value<QPixmap>().isNull() : !Value.value<QIcon>().isNull();
}
// Use the painted filename bounds for overlays as well as normal cell text.
QRect ProductNameTextRect(const CGridView* Owner, const QRect& Cell, bool HasIcon)
{
    const auto& Geometry = Owner->RecordGeometry();
    auto Rect = Cell.adjusted(8 + Geometry.sideMargin, 0, -8 - Geometry.sideMargin, 0);
    if (Geometry.twoLine) Rect.setLeft(Rect.left() + Owner->TwoLineTextIndent());
    else if (HasIcon) Rect.setLeft(Rect.left() + Owner->ListIconSize() + hc::view::ListIconTextGap(false));
    return Rect;
}
// 이름 앞 접두. Everything 결과는 "→ ", 평면 보기는 기준 폴더에 대한 상대 경로 + "\"다.
// 그리기와 이름 바꾸기 편집기 위치가 같은 계산을 쓴다. 접두가 길면 접두만 가운데를 줄이고 이름 몫을 남긴다.
struct ProductPrefix { QString text_; int width_ = 0; };
ProductPrefix ProductNamePrefix(const CGridView* Owner, const QModelIndex& Cell, const QFontMetrics& Metrics, int Available)
{
    if (Owner->EverythingPresentation()) { const auto Text = QStringLiteral("→ "); return {Text, Metrics.horizontalAdvance(Text)}; }
    if (!Owner->FlatPrefixVisible() || !Cell.isValid()) return {};
    const auto Relative = Cell.siblingAtColumn(0).data(CFSModel::FlatPrefixRole).toString();
    if (Relative.isEmpty()) return {};
    const auto Separator = QStringLiteral("\\");
    auto Text = Relative + Separator;
    const int Name = Metrics.horizontalAdvance(Cell.siblingAtColumn(0).data(Qt::DisplayRole).toString());
    const int Limit = std::max(Available - Name, Available / 3);
    if (Metrics.horizontalAdvance(Text) > Limit)
        Text = Metrics.elidedText(Relative, Qt::ElideMiddle, std::max(0, Limit - Metrics.horizontalAdvance(Separator))) + Separator;
    return {Text, Metrics.horizontalAdvance(Text)};
}
// QIcon::paint never enlarges a smaller pixmap, so pixmaps are drawn to fill the icon slot.
void PaintListIcon(QPainter* Painter, const QVariant& Value, const QRect& Rect)
{
    if (Value.metaType() != QMetaType::fromType<QPixmap>()) { Value.value<QIcon>().paint(Painter, Rect); return; }
    Painter->save(); Painter->setRenderHint(QPainter::SmoothPixmapTransform);
    Painter->drawPixmap(Rect, Value.value<QPixmap>()); Painter->restore();
}
// 종이색 1줄 목록의 열 머리글 높이(Carbon 시안 9a · CSS .lst.fl .lh).
constexpr int PaperListHeaderHeight = 40;
// 이름 바꾸기 입력 틀(Carbon 시안 .ren): 높이 28, 아이콘 4 px 왼쪽부터 이름 칸 끝 4 px 안쪽까지.
constexpr int RenameFrameHeight = 28;
constexpr int RenameFrameInset = 4;
// 이름 바꾸기 입력 틀. 편집기(QLineEdit) 바로 아래 형제로 두고 입력 칸 바탕 · 테두리 · 포커스 강조선을
// 스타일의 입력 칸 그림(PE_PanelLineEdit)으로 그린 뒤 파일 아이콘을 다시 그린다. 편집기는 바탕을 비워
// 글자 · 선택만 그리므로 이름 글자 위치(셀이 그린 자리)와 기존 편집기 위치는 그대로다.
class RenameFrame final : public QWidget
{
public:
    RenameFrame(QLineEdit* Editor, QWidget* Parent) : QWidget(Parent), editor_(Editor)
    {
        setObjectName("hc.file.renameFrame");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        Editor->installEventFilter(this);
    }
    void SetIcon(const QVariant& Icon, const QRect& Slot) { icon_ = Icon; iconSlot_ = Slot; update(); }

protected:
    bool eventFilter(QObject* Watched, QEvent* Event) override
    {
        if (Watched == editor_ && (Event->type() == QEvent::FocusIn || Event->type() == QEvent::FocusOut)) update();
        return QWidget::eventFilter(Watched, Event);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        QStyleOptionFrame Option;
        Option.initFrom(this);
        Option.rect = rect();
        Option.lineWidth = 1;
        Option.midLineWidth = 0;
        Option.state |= QStyle::State_Enabled | QStyle::State_Sunken;
        Option.state.setFlag(QStyle::State_HasFocus, editor_ && editor_->hasFocus());
        Option.state.setFlag(QStyle::State_MouseOver, false);
        style()->drawPrimitive(QStyle::PE_PanelLineEdit, &Option, &Painter, this);
        if (iconSlot_.isValid() && ProductHasIcon(icon_)) PaintListIcon(&Painter, icon_, iconSlot_);
    }

private:
    QPointer<QLineEdit> editor_;
    QVariant icon_;
    QRect iconSlot_;
};
// 제목표시줄에서 재생 중인 파일: 아이콘 자리에 막대 셋(재생) 또는 둘(일시정지)을 그린다.
// Animate면 막대가 0.9초 주기로 오르내린다(시안 B안). 뷰의 타이머가 그 칸만 다시 그린다.
void PaintNowPlaying(QPainter* Painter, const QRect& Rect, bool Playing, const QColor& Color, bool Animate)
{
    Painter->save(); Painter->setRenderHint(QPainter::Antialiasing); Painter->setPen(Qt::NoPen); Painter->setBrush(Color);
    const qreal Unit = Rect.width() / 14.0, Bottom = Rect.top() + 12 * Unit;
    if (Playing) {
        qreal Heights[] = {6, 9, 4.5};
        if (Animate) {
            static QElapsedTimer Clock; if (!Clock.isValid()) Clock.start();
            const auto Cycle = (Clock.elapsed() % 900) / 900.0;
            for (int Bar = 0; Bar < 3; ++Bar)
                Heights[Bar] = 9 * (0.35 + 0.65 * (0.5 - 0.5 * std::cos(qDegreesToRadians(360.0 * (Cycle + Bar / 3.0)))));
        }
        for (int Bar = 0; Bar < 3; ++Bar)
            Painter->drawRoundedRect(QRectF(Rect.left() + (2 + Bar * 3.8) * Unit, Bottom - Heights[Bar] * Unit, 2.4 * Unit, Heights[Bar] * Unit), 0.6 * Unit, 0.6 * Unit);
    } else {
        for (const qreal X : {3.6, 8.0}) Painter->drawRoundedRect(QRectF(Rect.left() + X * Unit, Rect.top() + 3 * Unit, 2.4 * Unit, 8 * Unit), 0.6 * Unit, 0.6 * Unit);
    }
    Painter->restore();
}
RecordState ProductRecordState(CGridView* Owner, const Qtitan::GridRow& Row)
{
    RecordState State;
    State.active = Owner->IsPanelActive();
    State.cursor = Owner->BaseView()->focusedRowIndex() == Row.rowIndex();
    State.marked = Owner->BaseView()->modelController()->isRowSelected(Row);
    const auto Index = Row.modelIndex(0);
    const auto Opacity = Index.data(CFsModelT::USR_ROLE_HIDDENOPACITY);
    State.hidden = Opacity.isValid() && Opacity.toDouble() < 1.0;
    return State;
}
class ProductRecordPainter final : public Qtitan::GridRecordPainter {
public:
    explicit ProductRecordPainter(CGridView* Owner) : owner_(Owner) {}
    static int spacing(const Qtitan::GridRecordPainter* Self,const Qtitan::GridRow& Row) {
        return static_cast<const ProductRecordPainter*>(Self)->owner_->RuleSpace(Row.rowIndex());
    }
    bool needsRecordLines() const override { return false; }
    bool paintGroupFocus(QPainter& Painter, const QRect& Rect, QWidget*) override
    {
        RecordState State;
        State.active = owner_->IsPanelActive();
        State.cursor = true;
        if (State.active && !Rect.isEmpty())
            paintRecordCursor(&Painter, Rect, owner_->RecordGeometry(), owner_->ListAppearance(), State, owner_->RecordColors());
        return true;
    }
    void paintBackground(QPainter& Painter, const Record& Value, QWidget*) override
    {
        auto State = ProductRecordState(owner_, owner_->BaseView()->getRow(Value.rowIndex));
#ifdef HC_INSPECTOR_ENABLED
        hc::inspector::GridAdapter::Sample Measure(inspector_.data(),"ProductRecordPainter.paint");
#endif

#ifdef HC_INSPECTOR_ENABLED
        const bool PreviewRow=inspector_ && inspector_->MatchesRow(Value.index);
        if (PreviewRow) inspector_->State(State);
#endif

        auto Group = Value.index.data(CFSModel::FileColorOverrideRole).toBool()
            ? Value.index.data(Qt::BackgroundRole).value<QColor>() : QColor{};
#ifdef HC_INSPECTOR_ENABLED
        if (PreviewRow && !inspector_->options_.value("applyColorRole").toBool()) Group={};
#endif
        paintRecordBackground(&Painter, Value.rect, owner_->RecordGeometry(), owner_->ListAppearance(),
            State, Value.rowIndex % 2 != 0, owner_->RecordColors(), Group);
        owner_->RecordStartupPaint(Value.index,1);
    }
    void paintOverlay(QPainter& Painter, const Record& Value, QWidget*) override
    {
        auto State = ProductRecordState(owner_, owner_->BaseView()->getRow(Value.rowIndex));
#ifdef HC_INSPECTOR_ENABLED
        hc::inspector::GridAdapter::Sample Measure(inspector_.data(),"ProductRecordPainter.paint");
#endif

#ifdef HC_INSPECTOR_ENABLED
        const bool PreviewRow=inspector_ && inspector_->MatchesRow(Value.index);
        if (PreviewRow) inspector_->State(State);
#endif

        auto Effects = Value.index.data(CFSModel::FileEffectsRole).toJsonObject();
#ifdef HC_INSPECTOR_ENABLED
        if (PreviewRow) {
            if (!inspector_->options_.value("drawEffects").toBool()) Effects={};
            if (!inspector_->options_.value("drawFocus").toBool()) State.cursor=false;
        }
#endif

        if (owner_->IsTwoLine()) {
            // The icon spans both lines: centered on the record block and aligned with the cell padding.
            const auto Icon = Value.index.data(Qt::DecorationRole);
            const auto& Geometry = owner_->RecordGeometry();
            int Size = owner_->ListIconSize();
            int Left = Value.rect.left() + Geometry.sideMargin + 8;
#ifdef HC_INSPECTOR_ENABLED
            if (inspector_ && inspector_->Matches(Value.index.siblingAtColumn(0))) {
                const auto& Opt = inspector_->options_;
                if (Opt.value("iconSize").toInt()) Size = Opt.value("iconSize").toInt();
                if (!Opt.value("showIcon").toBool()) Size = 0;
                Left += Opt.value("margin").toInt();
            }
#endif
            const auto Block = Geometry.block(Value.rect);
            bool Cut=Value.index.data(CFSModel::ClipboardCutRole).toBool();
#ifdef HC_INSPECTOR_ENABLED
            if (PreviewRow && inspector_->options_.value("cut").toInt()) Cut=inspector_->options_.value("cut").toInt()==2;
#endif
            Painter.save(); Painter.setOpacity(std::min({Cut ? 0.5 : 1.0,
                State.hidden ? 0.6 : 1.0, Effects["dim"].toBool() ? 0.55 : 1.0}));
            if (Size > 0) PaintListIcon(&Painter, Icon, QRect(Left, qRound(Block.center().y() - Size / 2.0), Size, Size));
            Painter.restore();
        }
        paintRecordCursor(&Painter, Value.rect, owner_->RecordGeometry(), owner_->ListAppearance(), State, owner_->RecordColors());
        Painter.save(); if (Effects["dim"].toBool()) Painter.setOpacity(Painter.opacity() * 0.55);
        hc::ui::PaintFileRuleBorder(&Painter, Value.rect, Value.index.data(Qt::ForegroundRole).value<QColor>(), Effects);
        hc::ui::PaintFileRulePending(&Painter, Value.rect, Effects);
        owner_->RecordStartupPaint(Value.index,4);
        Painter.restore();
    }
private:
    CGridView* owner_;
#ifdef HC_INSPECTOR_ENABLED
    QPointer<hc::inspector::GridAdapter> inspector_=hc::inspector::GridAdapter::Find(owner_);
#endif
};
class ProductCellDelegate final : public QStyledItemDelegate {
public:
    explicit ProductCellDelegate(CGridView* Owner, QObject* Parent) : QStyledItemDelegate(Parent), owner_(Owner) {}
    QWidget* createEditor(QWidget* Parent, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
    {
        auto* Editor = QStyledItemDelegate::createEditor(Parent, Option, Index);
        if (auto* Input = qobject_cast<QLineEdit*>(Editor)) {
            // Qtitan's adapter has a temporary model: update its editing value
            // on each user edit so drafts survive theme changes and cancel.
            connect(Input, &QLineEdit::textEdited, Input, [this, Input] {
                emit const_cast<ProductCellDelegate*>(this)->commitData(Input);
            });
        }
        return Editor;
    }

#ifdef HC_INSPECTOR_ENABLED
    QSize sizeHint(const QStyleOptionViewItem& Option,const QModelIndex& Index) const override
    {
#ifdef HC_INSPECTOR_ENABLED
        hc::inspector::GridAdapter::Sample Measure(inspector_.data(),"ProductCellDelegate.sizeHint");
#endif
        return QStyledItemDelegate::sizeHint(Option,Index);
    }
#endif
    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
    {

#ifdef HC_INSPECTOR_ENABLED
        hc::inspector::GridAdapter::Sample Measure(inspector_.data(),"ProductCellDelegate.paint");
#endif
        const auto Source = Index.data(Qtitan::QueryIndexRole).value<QModelIndex>();
        const auto Cell = Source.isValid() ? Source : Index;
        const auto* GridOption = qstyleoption_cast<const Qtitan::GridEditorStyleOption*>(&Option);
        const auto Row = GridOption && GridOption->viewRowIndex >= 0 && Source.isValid()
            ? owner_->BaseView()->getRow(GridOption->viewRowIndex) : owner_->BaseView()->getRow(Cell);
        if (!Row.isValid()) return;
        auto State = ProductRecordState(owner_, Row);
#ifdef HC_INSPECTOR_ENABLED
        const auto BeforeState=State;
        const auto* Opt=inspector_ && inspector_->Matches(Cell)?&inspector_->options_:nullptr;
        if (Opt) inspector_->State(State);
#endif
        const auto& Appearance = owner_->ListAppearance();
        const auto& Geometry = owner_->RecordGeometry();
        const auto& Colors = owner_->RecordColors();
        auto Text = textColors(Colors, Appearance, State, Geometry.twoLine, Geometry.separator);
        const auto Read=[&](int Role=Qt::DisplayRole) {
#ifdef HC_INSPECTOR_ENABLED
            if (inspector_ && inspector_->measuring_) return inspector_->Read(Cell,Role);
#endif
            return Cell.data(Role);
        };
        QFont Font = Read(Qt::FontRole).value<QFont>();
#ifdef HC_INSPECTOR_ENABLED
        if (Opt && !Opt->value("applyFontRole").toBool()) Font=Option.font;
#endif

        if (Font.family().isEmpty()) Font = Option.font;
        const bool Name = Cell.column() == 0;
        if (!Name) {
            // 직접 지정한 다른 컬럼 글꼴은 목록 글꼴 자리만 바꾸고, 파일 그룹이 정한 글꼴 종류는 유지한다.
            if (!owner_->OtherColumnFamily().isEmpty() && Font.family() == Option.font.family()) Font.setFamily(owner_->OtherColumnFamily());
            Font = fm::style::pixelFontExact(Font, owner_->OtherColumnPx(), Font.weight());
        }
        if (Text.bold && Name) Font.setBold(true);
        int NowPlaying = Name ? Read(CFSModel::NowPlayingRole).toInt() : 0;
        bool Cut=Name && !Geometry.twoLine && Read(CFSModel::ClipboardCutRole).toBool();
#ifdef HC_INSPECTOR_ENABLED
        if (Opt) {
            if (Name && Opt->value("playing").toInt()) NowPlaying=Opt->value("playing").toInt()-1;
            if (Opt->value("cut").toInt()) Cut=Opt->value("cut").toInt()==2;
        }
#endif

        if (NowPlaying) Font.setBold(true);
        QColor Foreground = Name ? Text.name : Text.meta;
        if (Cell.siblingAtColumn(0).data(CFSModel::FileColorOverrideRole).toBool() && !State.marked)
            Foreground = Read(Qt::ForegroundRole).value<QColor>();
        if (!Name && Cell.data(CFSModel::ColumnStateRole).toInt() == int(hc::columns::ValueState::Pending))
            Foreground.setAlphaF(Foreground.alphaF() * 0.55);
        auto Rect = Option.rect.adjusted(8 + Geometry.sideMargin, 0, -8 - Geometry.sideMargin, 0);
#ifdef HC_INSPECTOR_ENABLED

        QRect PreviewIcon;
        Qt::Alignment Actual=Qt::AlignLeft|Qt::AlignVCenter;
        if (Opt) {
            Actual=inspector_->Align(Actual);
            if (!Opt->value("applyColorRole").toBool()) Foreground=Name?Text.name:Text.meta;
            if (Opt->value("overrideFont").toBool()) Font=Opt->value("font").value<QFont>();
            const auto Bg=Opt->value("background").value<QColor>();
            if (Bg.isValid()) Painter->fillRect(Option.rect,Bg);
            if (Opt->value("hover").toBool()) {
                auto Highlight=Option.palette.highlight().color(); Highlight.setAlpha(60);
                Painter->fillRect(Option.rect,Highlight);
            }
        }
        if (Opt) {
            const auto Color = Opt->value("foreground").value<QColor>();
            if (Color.isValid()) Foreground = Color;
            if (Opt->value("dim").toBool()) Foreground.setAlphaF(Foreground.alphaF()*0.5);
            if (Opt->value("bold").toBool()) Font.setBold(true);
            Rect.adjust(Opt->value("margin").toInt(),0,-Opt->value("margin").toInt(),0);
        }
#endif
        Painter->save(); Painter->setFont(Font); Painter->setPen(Foreground);
        auto Effects = Read(CFSModel::FileEffectsRole).toJsonObject();
        if (!Name && Effects.contains("gitTone")) {
            // 비교 결과는 확장자 분류색과 독립적이다. 열을 옮기더라도 같은 의미로 보인다.
            const auto Tone = Effects["gitTone"].toString();
            Font.setWeight(Tone == "same" || Tone == "normal" ? QFont::Normal : QFont::Bold);
            // 진한 선택 바탕에서는 나머지 칸과 같은 반전 글색을 쓴다.
            using fm::style::Token;
            const bool Inverted = invertedCursor(Appearance, State) ||
                (State.marked && (Appearance.invertSelection || (State.active && Colors.fillsSelection())));
            Foreground = Inverted ? Text.meta : Colors[Tone == "missing" ? Token::Danger :
                Tone == "same" ? Token::Fg2 : Token::Fg];
            if (!Inverted && State.marked && Tone == "missing") {
                // 표준 테마는 옅은 선택색 위에도 삭제를 빨강으로 구별한다.
                const auto Background = Colors[State.active ? Token::Sel : Token::SelIn];
                for (int Step = 0; Step < 4 && fm::style::contrastRatio(Foreground, Background) < 4.5; ++Step)
                    Foreground = Background.lightnessF() < 0.5 ? Foreground.lighter(110) : Foreground.darker(110);
            }
            Painter->setFont(Font);
            Painter->setPen(Foreground);
        }
#ifdef HC_INSPECTOR_ENABLED
        if (Opt && !Opt->value("drawEffects").toBool()) Effects={};
#endif

        const QFontMetrics Metrics(Font);
        // 평면 트리(시안 E): 이름 칸을 깊이만큼 들여 쓰고, 폴더 행에는 접기 표시를 그린다.
        auto NameCell = Option.rect;
        if (Name && owner_->FlatTreeVisible()) {
            int Depth = Read(CFSModel::FlatTreeDepthRole).toInt();
            bool Lines=owner_->FlatTreeLines();
#ifdef HC_INSPECTOR_ENABLED
            if (Opt) {
                if (Opt->value("depth").toInt()>=0) Depth=Opt->value("depth").toInt();
                Lines=Opt->value("drawTreeLines").toBool();
            }
#endif

            const int Step = CGridView::FlatTreeStep;
            const int Left = Option.rect.left() + 8 + Geometry.sideMargin;
            if (Lines) {
                auto Guide = Foreground; Guide.setAlphaF(Guide.alphaF() * 0.25); Painter->setPen(Guide);
                for (int Level = 0; Level < Depth; ++Level) { const int X = Left + Level * Step + Step / 2; Painter->drawLine(X, Option.rect.top(), X, Option.rect.bottom()); }
                Painter->setPen(Foreground);
            }
            if (const auto Expander = Read(CFSModel::FlatTreeExpanderRole); Expander.isValid()) {
                // 0 펼침 · 1 접힘. 삼각형은 글꼴과 무관하게 직접 그린다.
                const QRect Box(Left + Depth * Step, Geometry.block(Option.rect).center().y() - Step / 2, Step, Step);
                QPolygonF Arrow;
                if (Expander.toInt() == 1) Arrow << QPointF(Box.left() + Step * 0.35, Box.top() + Step * 0.25) << QPointF(Box.left() + Step * 0.7, Box.center().y() + 0.5) << QPointF(Box.left() + Step * 0.35, Box.top() + Step * 0.75);
                else Arrow << QPointF(Box.left() + Step * 0.25, Box.top() + Step * 0.38) << QPointF(Box.left() + Step * 0.75, Box.top() + Step * 0.38) << QPointF(Box.center().x() + 0.5, Box.top() + Step * 0.72);
                Painter->save(); Painter->setRenderHint(QPainter::Antialiasing); auto Fill = Foreground; Fill.setAlphaF(Fill.alphaF() * 0.75);
                Painter->setPen(Qt::NoPen); Painter->setBrush(Fill); Painter->drawPolygon(Arrow); Painter->restore();
            }
            NameCell.setLeft(NameCell.left() + (Depth + 1) * Step);
            Rect.setLeft(Rect.left() + (Depth + 1) * Step);
        }
        if (Name) {
            const auto Icon = Read(Qt::DecorationRole);
            bool HasIcon = ProductHasIcon(Icon);
#ifdef HC_INSPECTOR_ENABLED
            if (Opt && !Opt->value("showIcon").toBool()) HasIcon = false;
#endif
            if (!Geometry.twoLine && HasIcon) {
                int Size = owner_->ListIconSize();
#ifdef HC_INSPECTOR_ENABLED
                if (Opt && Opt->value("iconSize").toInt()) Size = Opt->value("iconSize").toInt();
#endif
                const auto Block = Geometry.block(Option.rect);
                const QRect IconRect(Rect.left(), qRound(Block.center().y() - Size / 2.0), Size, Size);
#ifdef HC_INSPECTOR_ENABLED
                PreviewIcon = IconRect;
#endif
                if (NowPlaying) PaintNowPlaying(Painter, IconRect, NowPlaying == 1, Foreground, owner_->NowPlayingAnimating());
                else {
                    Painter->setOpacity(std::min({Cut ? 0.5 : 1.0,
                        State.hidden ? 0.6 : 1.0, Effects["dim"].toBool() ? 0.55 : 1.0}));
                    PaintListIcon(Painter, Icon, IconRect);
                    Painter->setOpacity(1.0);
                }
            }
            Rect = ProductNameTextRect(owner_, NameCell, HasIcon);
#ifdef HC_INSPECTOR_ENABLED
            if (Opt) {
                const int Margin = Opt->value("margin").toInt();
                int Delta = PreviewIcon.isValid() ? PreviewIcon.width() - owner_->ListIconSize() + Opt->value("iconGap").toInt() : 0;
                if (Geometry.twoLine) {
                    const int Size = Opt->value("iconSize").toInt();
                    Delta = Opt->value("showIcon").toBool() ? (Size ? Size - owner_->ListIconSize() : 0) + Opt->value("iconGap").toInt()
                        : -owner_->TwoLineTextIndent();
                }
                Rect.adjust(Margin + Delta,0,-Margin,0);
            }
#endif
            const bool Directory = (Read(CFsModelT::USR_ROLE_ATTRIBUTE).toUInt() & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (const auto Prefix = ProductNamePrefix(owner_, Cell, Metrics, Rect.width()); !Prefix.text_.isEmpty()) {
                // 평면 보기의 상대 경로는 이름보다 흐리게 그린다. Everything의 "→ "는 이름 색 그대로다.
                if (owner_->FlatPrefixVisible() && owner_->FlatPrefixDim()) { auto Dim = Foreground; Dim.setAlphaF(Dim.alphaF() * 0.6); Painter->setPen(Dim); }
                Painter->drawText(Rect, Qt::AlignLeft | Qt::AlignVCenter, Prefix.text_);
                Painter->setPen(Foreground);
                Rect.setLeft(Rect.left() + Prefix.width_);
            }
            auto Caption = Read().toString();
#ifdef HC_INSPECTOR_ENABLED
            if (Opt && !Opt->value("display").toString().isEmpty()) Caption = Opt->value("display").toString();
#endif
            auto Shown = ElideFileName(Caption, Metrics, Rect.width(), Appearance.nameElide, Directory);
#ifdef HC_INSPECTOR_ENABLED
            if (Opt && Opt->value("elide").toInt()) Shown=Metrics.elidedText(Caption,Qt::TextElideMode(Opt->value("elide").toInt()-1),Rect.width());
            if (Opt && Opt->value("readOnly").toInt()==2) Shown.prepend(QStringLiteral("[R] "));
#endif

            if (Effects["dim"].toBool()) Painter->setOpacity(0.55);
            const auto Query = owner_->property("hc.quickFind.text").toString();
            if (owner_->property("hc.quickFind.highlight").toBool() && !Query.isEmpty() &&
                hc::quickfind::Matches(Read(Qt::EditRole).toString(), Query, owner_->property("hc.quickFind.match").toString()))
                hc::quickfind::PaintHighlightedText(Painter, Rect, Shown, Query, Qt::AlignLeft, owner_->property("hc.quickFind.match").toString());
            else {
#ifdef HC_INSPECTOR_ENABLED
                if (Opt) Painter->drawText(Rect,Actual,Shown);
                else
#endif
                Painter->drawText(Rect, Qt::AlignLeft | Qt::AlignVCenter, Shown);
            }
        } else {
            if (Effects["dim"].toBool()) Painter->setOpacity(0.55);
            const auto* Column = owner_->BaseView()->getColumnByModelColumn(Cell.column());
            Qt::Alignment Alignment = hc::ui::CellAlignment(Column) | Qt::AlignVCenter;
#ifdef HC_INSPECTOR_ENABLED
            Actual=Alignment=Opt?inspector_->Align(Alignment):Alignment;
#endif

            if (Geometry.twoLine && Column->visualIndex() == 1) Rect.setLeft(Rect.left() + owner_->TwoLineTextIndent());
            const bool Path = owner_->EverythingPresentation() && Column->property("hc.everything.path").toBool();
            Painter->drawText(Rect, Alignment, Metrics.elidedText(Read().toString(), Path ? Qt::ElideMiddle : Qt::ElideRight, Rect.width()));
        }
#ifdef HC_INSPECTOR_ENABLED
        if (inspector_ && (inspector_->picked_==Cell || (Opt && !inspector_->picked_.isValid()))) {
            inspector_->Painted("ProductCellDelegate",Cell.row(),Cell.column(),Option.rect,Rect,PreviewIcon,Font);
            inspector_->Guides(Painter,Option.rect,Rect,PreviewIcon,Font,Actual);
            auto& Values=inspector_->last_;
            Values["original.marked"]=BeforeState.marked;
            Values["original.hidden"]=BeforeState.hidden;
            Values["original.focus"]=BeforeState.cursor;
            Values["original.active"]=BeforeState.active;
            Values["effective.active"]=State.active;
            Values["effective.marked"]=State.marked;
            Values["effective.hidden"]=State.hidden;
            Values["effective.focus"]=State.cursor && (!Opt || Opt->value("drawFocus").toBool());
            Values["effective.effects"]=QString::fromUtf8(QJsonDocument(Effects).toJson(QJsonDocument::Compact));
            Values["effective.playing"]=NowPlaying;
            Values["effective.cut"]=Geometry.twoLine?(Opt && Opt->value("cut").toInt()?
                Opt->value("cut").toInt()==2:Read(CFSModel::ClipboardCutRole).toBool()):Cut;
            Values["RecordColors.name"]=Text.name;
            Values["RecordColors.meta"]=Text.meta;
        }
#endif
        Painter->restore();
        if(Name)owner_->RecordStartupPaint(Cell,2);
    }
private:
    CGridView* owner_;
#ifdef HC_INSPECTOR_ENABLED
    QPointer<hc::inspector::GridAdapter> inspector_=hc::inspector::GridAdapter::Find(owner_);
#endif
};
class ProductThumbnailDelegate final : public QStyledItemDelegate {
public:
    ProductThumbnailDelegate(QAbstractItemDelegate* Base, CGridView* Owner, QObject* Parent) : QStyledItemDelegate(Parent), base_(Base), owner_(Owner) {}
    QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const override {
#ifdef HC_INSPECTOR_ENABLED
        hc::inspector::GridAdapter::Sample Measure(inspector_.data(),"ProductThumbnailDelegate.sizeHint");
#endif
        return base_->sizeHint(Option, Index);
    }
    void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override {
#ifdef HC_INSPECTOR_ENABLED
        hc::inspector::GridAdapter::Sample Measure(inspector_.data(),"ProductThumbnailDelegate.paint");
        const bool Preview = inspector_ && inspector_->Matches(Index);
        if (Preview) {
            Painter->save();
            if (inspector_->options_.value("dim").toBool()) Painter->setOpacity(0.55);
        }
#endif
        base_->paint(Painter, Option, Index);
#ifdef HC_INSPECTOR_ENABLED
        if (Preview) {
            inspector_->Painted("ProductThumbnailDelegate",Index.row(),Index.column(),Option.rect,{},{},Option.font);
            if (inspector_->options_.value("showRects").toBool()) {
                Painter->setPen(Option.palette.highlight().color());
                Painter->drawRect(Option.rect.adjusted(0,0,-1,-1));
            }
            Painter->restore();
        }
#endif
        const auto Effects = Index.data(CFSModel::FileEffectsRole).toJsonObject();
        hc::ui::PaintFileRuleBorder(Painter, Option.rect, Index.data(Qt::ForegroundRole).value<QColor>(), Effects);
        hc::ui::PaintFileRulePending(Painter, Option.rect, Effects);
        owner_->RecordStartupPaint(owner_->Thumbnails()->SourceIndex(Index.row()),7);
    }
    bool editorEvent(QEvent* Event, QAbstractItemModel* Model, const QStyleOptionViewItem& Option, const QModelIndex& Index) override {
        return base_->editorEvent(Event, Model, Option, Index);
    }
private:
    QPointer<QAbstractItemDelegate> base_; CGridView* owner_;
#ifdef HC_INSPECTOR_ENABLED
    QPointer<hc::inspector::GridAdapter> inspector_=hc::inspector::GridAdapter::Find(owner_);
#endif
};
}

DECLARE_CMNLIBSV2_NAMESPACE

//////////////////////////////////////////////////////////////////////////////
///

namespace {
class SystemRecordPainter final : public QObject, public Qtitan::GridRecordPainter
{
public:
    SystemRecordPainter(Qtitan::GridViewBase* View, int UnsupportedCellRole, bool Navigation)
        : QObject(View->grid()), view_(View), unsupportedCellRole_(UnsupportedCellRole), navigation_(Navigation)
    {
        if (!unsupportedCellRole_) {
            // 첫 표시가 생기거나 마지막 표시가 풀리면 현재 줄의 바탕도 바뀐다.
            connect(View, &Qtitan::GridViewBase::selectionChanged, View->grid()->viewport(), [View] { View->grid()->viewport()->update(); });
            return;
        }
        auto* Viewport = View->grid()->viewport();
        underline_ = new QWidget(Viewport);
        underline_->setAttribute(Qt::WA_TransparentForMouseEvents);
        underline_->installEventFilter(this);
        underline_->setObjectName("tagColumnUnderline");
        Viewport->installEventFilter(this);
        connect(View, &Qtitan::GridViewBase::focusColumnChanged, Viewport, [Viewport] { Viewport->update(); });
    }

    void paintBackground(QPainter& Painter, const Record& Value, QWidget* Grid) override
    {
        const auto& Colors = fm::style::themeColorsFor(Grid);
        const auto Geometry = RecordGeometry::make(Colors.design(), false, appearance_);
        const auto State = state(Value, Grid);
        if (!unsupportedCellRole_) {
            // 시스템 도구의 선택은 옅은 강조색이다. 글자색과 흐린 글자(중지된 서비스)를 그대로 읽는다.
            // 표시한 줄이 없으면 명령은 현재 줄에 듣는다. 그 줄도 같은 색으로 알린다.
            // 고르지 않은 줄에는 모델이 준 분류 색(프로세스의 종류)을 칠한다.
            Painter.fillRect(Value.rect, Colors[fm::style::Token::Surface]);
            const auto Kind = Value.index.data(Qt::BackgroundRole);
            const auto* Marks = view_->selection();
            const bool Target = State.marked || (view_->focusedRowIndex() == Value.rowIndex && (!Marks || Marks->isEmpty()));
            const QColor Fill = Target ? Colors[State.active || navigation_ ? fm::style::Token::AccentSoft : fm::style::Token::SelIn]
                : Kind.typeId() == QMetaType::QBrush ? Kind.value<QBrush>().color() : Kind.value<QColor>();
            if (Fill.isValid()) Painter.fillRect(Value.rect, Fill);
            return;
        }
        paintRecordBackground(&Painter, Value.rect, Geometry, appearance_, State, Value.alternate, Colors);
        // 태그 목록의 선택도 옅은 강조색이다. 편집할 칸은 그 위에 흰 칸으로 뜬다.
        using fm::style::Token;
        if (State.marked && State.active) Painter.fillRect(Value.rect, Colors[Token::AccentSoft]);
        int Left = Value.rect.left();
        for (auto* C = view_->getFirstColumn(); C; C = view_->getNextColumn(C)) {
            const QRect Cell(Left, Value.rect.top(), C->width(), Value.rect.height());
            Left += C->width();
            if (unsupported(Value, C)) {
                auto Ink = Colors[Token::Fg];
                Ink.setAlphaF(0.12);
                Painter.fillRect(Cell, QBrush(Ink, Qt::BDiagPattern));
            } else if (State.cursor && State.active && C->index() == view_->focusedColumnIndex()) {
                Painter.fillRect(Cell, Colors[State.marked ? Token::Surface : Token::AccentSoft]);
            }
        }
    }

    void paintOverlay(QPainter& Painter, const Record& Value, QWidget* Grid) override
    {
        const auto State = state(Value, Grid);
        if (!State.cursor) return;
        const auto& Colors = fm::style::themeColorsFor(Grid);
        if (!unsupportedCellRole_ || State.active)
            paintRecordCursor(&Painter, Value.rect, RecordGeometry::make(Colors.design(), false, appearance_), appearance_, State, Colors);
        if (!unsupportedCellRole_) return;
        using fm::style::Token;
        Painter.save();
        Painter.setRenderHint(QPainter::Antialiasing, false);
        Painter.setBrush(Qt::NoBrush);
        if (!State.active) {
            Painter.setPen(QPen(Colors[Token::Fg3], 1, Qt::DashLine));
            Painter.drawRect(Value.rect.adjusted(0, 0, -1, -1));
        }
        const auto* Column = view_->getColumn(view_->focusedColumnIndex());
        if (Column && Column->isVisible()) {
            const auto Missing = unsupported(Value, Column);
            const auto Ink = State.active ? Token::Focus : Token::Fg3;
            Painter.setPen(QPen(Colors[Ink], 1, !State.active || Missing ? Qt::DashLine : Qt::SolidLine));
            const QRect Cell(Value.rect.left() + offset(Column), Value.rect.top(), Column->width(), Value.rect.height());
            Painter.drawRect(Cell.adjusted(1, 1, -2, -2));
        }
        Painter.restore();
    }

private:
    bool unsupported(const Record& Value, const Qtitan::GridColumnBase* Column) const
    {
        return Value.index.siblingAtColumn(view_->getDataBinding(Column)->column()).data(unsupportedCellRole_).toBool();
    }

    int offset(const Qtitan::GridColumnBase* Column) const
    {
        int Left = 0;
        for (auto* C = view_->getFirstColumn(); C && C != Column; C = view_->getNextColumn(C)) Left += C->width();
        return Left;
    }

    bool eventFilter(QObject* Watched, QEvent* Event) override
    {
        if (Event->type() != QEvent::Paint) return false;
        if (Watched == underline_) {
            // The viewport style can replace a child's Window palette on polish.
            QPainter Painter(underline_);
            Painter.fillRect(underline_->rect(), fm::style::themeColorsFor(view_->grid())[fm::style::Token::Focus]);
            return true;
        }
        // Header and rows have separate paint passes. Follow the actual header
        // hit rectangle on scroll, reorder and resize without intercepting input.
        auto* Grid = view_->grid();
        const bool Active = Grid->hasFocus() || Grid->isAncestorOf(QApplication::focusWidget());
        QRect Line;
        const auto* Column = view_->getColumn(view_->focusedColumnIndex());
        if (Active && Column && Column->isVisible()) {
            const int Left = offset(Column) - view_->horizontalScrollBar()->value();
            const auto Width = static_cast<QWidget*>(Watched)->width();
            const int X = (qMax(0, Left) + qMin(Width, Left + Column->width())) / 2;
            const auto Hit = Grid->hitInfo(QPoint(X, view_->options().columnHeight() / 2));
            if (Hit.columnIndex() == Column->index() && Hit.info() == Qtitan::GridHitInfo::Column) {
                Line = Hit.rect();
                Line.setTop(Line.bottom() - 1);
            }
        }
        underline_->setGeometry(Line);
        return false;
    }

    RecordState state(const Record& Value, QWidget* Grid) const
    {
        auto* Focus = QApplication::focusWidget();
        const bool Active = Focus && (Grid == Focus || Grid->isAncestorOf(Focus));
        RecordState State;
        State.active = Active;
        State.marked = Value.state.testFlag(QStyle::State_Selected);
        State.cursor = (Active || unsupportedCellRole_) && view_->focusedRowIndex() == Value.rowIndex;
        return State;
    }

    Qtitan::GridViewBase* view_;
    int unsupportedCellRole_;
    bool navigation_;
    QWidget* underline_ = nullptr;
    fm::filelist::ListAppearance appearance_;
};
}

void CViewT::useListBackground()
{
    const auto Apply = [this] {
        auto Colors = palette();
        Colors.setColor(QPalette::Window, fm::style::ThemeManager::instance().colors()[fm::style::Token::Surface]);
        setPalette(Colors);
    };
    Apply();
    setAutoFillBackground(true);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, Apply);
}

void CViewT::useFileRowFocus(Qtitan::GridViewBase* View, int UnsupportedCellRole, bool Navigation)
{
    View->setRecordPainter(new SystemRecordPainter(View, UnsupportedCellRole, Navigation));
    auto* Grid = View->grid();
    connect(qApp, &QApplication::focusChanged, Grid, [Grid](QWidget* Before, QWidget* After) {
        const auto Contains = [Grid](QWidget* Widget) { return Widget && (Grid == Widget || Grid->isAncestorOf(Widget)); };
        if (Contains(Before) != Contains(After)) Grid->viewport()->update();
    });
}

// 보통 = 30(Carbon 결정 6). 시스템 도구는 화면 글꼴로 그리므로 그 글꼴이 더 크면 글꼴 높이 + 4 가 이긴다.
void CViewT::fitListRows(Qtitan::GridViewBase* View)
{
    auto Appearance = hc::ui::ReadFilePanelSettings(
        hc::settings::AppSettings().Read(hc::settings::Section::General).toObject().value("filePanel").toObject()).appearance_;
    const auto ListFont = TyStColorSchemeMgr::GetInstance()->Current().FileList_Font;
    // 파일 목록(CGridView::applyPresentation)과 같은 계산: 픽셀 크기, 없으면 포인트 크기를 화면 DPI로 바꾼다.
    Appearance.fontPx = QFontMetrics(ListFont).height() > 0
        ? (ListFont.pixelSize() > 0 ? ListFont.pixelSize() : qRound(ListFont.pointSizeF() * View->grid()->logicalDpiY() / 72.0)) : 13;
    const auto Geometry = fm::filelist::detail::RecordGeometry::make(fm::style::ThemeManager::instance().colors().design(), false, Appearance);
    const int Height = std::max(Geometry.cellHeight(), QFontMetrics(View->grid()->font()).height() + 4);
    if (View->options().cellHeight() != Height) View->options().setCellHeight(Height);
}

CViewT::CViewT( QWidget* Parent, Qt::WindowFlags f )
    : QWidget( Parent, f )
{
}

void CViewT::ApplyColorScheme( const TyColorScheme& ColorScheme )
{
    
}

bool CViewT::eventFilter( QObject* Watched, QEvent* Event )
{
    if( Event->type() == QEvent::FocusIn )
    {
        emit sig_NotifyViewActivated();

        //const auto Grid = qobject_cast< Qtitan::Grid* >( Watched );
        //if( Grid != nullptr && dynamic_cast< QFocusEvent* >( Event )->gotFocus() == true )
        //    emit sig_NotifyPanelActivated();
    }

    return QWidget::eventFilter( Watched, Event );
}

//////////////////////////////////////////////////////////////////////////////
///

CGridView::CGridView( QWidget* Parent, Qt::WindowFlags f )
    : CViewT( Parent, f )
{
    ( void )winId();
    setAttribute( Qt::WA_KeyCompression, true );
    setAttribute( Qt::WA_InputMethodEnabled, true );

    viewMode_ = VM_GRID;

    vbox_ = new QVBoxLayout;
    grid_ = new Qtitan::Grid;
    grid_->setProperty("hc.fileGrid", true);

    grid_->setViewType( Qtitan::Grid::BandedTableView );
    grid_->setSizePolicy( QSizePolicy( QSizePolicy::Policy::Expanding, QSizePolicy::Policy::Expanding ) );
    grid_->setAttribute( Qt::WA_KeyCompression, true );
    grid_->setAttribute( Qt::WA_InputMethodEnabled, true );
    grid_->viewport()->setAttribute( Qt::WA_KeyCompression, true );
    grid_->viewport()->setAttribute( Qt::WA_InputMethodEnabled, true );
    grid_->viewport()->setFocusPolicy( Qt::StrongFocus );

    grid_->installEventFilter( this );
    grid_->viewport()->installEventFilter(this);
    grid_->setAcceptDrops(true);
    grid_->viewport()->setAcceptDrops(true);
    // 재생 중 행의 막대 애니메이션. 보이는 재생 행의 이름 칸 하나만 다시 그린다.
    nowPlayingTimer_.setInterval(100);
    connect(&nowPlayingTimer_, &QTimer::timeout, this, [this] {
        if (!NowPlayingAnimating() || IsThumbnailMode() || IsTwoLine()) return;
        for (const auto& Hit : grid_->hitInfoAll())
            if (Hit.info() == Qtitan::GridHitInfo::Cell && Hit.modelIndex().column() == 0 && Hit.modelIndex().data(CFSModel::NowPlayingRole).toInt() == 1) {
                grid_->viewport()->update(Hit.rect()); break;
            }
    });
    viewClickTimer_.setSingleShot(true);
    connect(&viewClickTimer_, &QTimer::timeout, this, [this] {
        const QModelIndex Index = mouseRenameIndex_; mouseRenameIndex_ = QPersistentModelIndex{};
        const auto Focus = QApplication::focusWidget();
        if (!panelActive_ || !Index.isValid() || IsEditing() || !Focus
            || (Focus != grid_ && !grid_->isAncestorOf(Focus)) || view_->focusedRow().modelIndex(0) != Index) return;
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge())
            Bridge->RunFrom(this, [&](CommandWindow*) { Bridge->PromptFileOperation("hc.file.rename", "cell-click", Index); });
    });
    renameTimer_.setInterval(30);
    connect(&renameTimer_, &QTimer::timeout, this, [this] {
        if (renameAwaitingRefresh_) continueRename();
        else if (renameEditor_) positionRenameEditor();
    });

    grid_->setContextMenuPolicy( Qt::CustomContextMenu );

    view_ = grid_->view< GridBandedTableView >();
#ifdef HC_INSPECTOR_ENABLED
    auto* Inspect=hc::inspector::GridAdapter::Bind(this, view_, "GridBandedTableView", true);
    Inspect->Surface(grid_);
    Inspect->appearance_=[this] {
        return QVariantMap{{"owner",objectName()},{"ListAppearance.fontPx",ListAppearance().fontPx},
            {"ListIconSize",ListIconSize()},{"RecordGeometry.sideMargin",RecordGeometry().sideMargin},
            {"RecordGeometry.twoLine",RecordGeometry().twoLine},{"presentation",IsThumbnailMode()?"ProductThumbnailDelegate":"ProductCellDelegate"},
            {"source","cmpView.cpp · ProductRecordPainter / paint"}};
    };
    Inspect->roles_=[this](QModelIndex I) {
        const auto* Column=view_->getColumnByModelColumn(I.column());
        return QVariantMap{{"columnId",Column?Column->property("hc.columnId"):QVariant()},
            {"FileColorOverrideRole",I.siblingAtColumn(0).data(CFSModel::FileColorOverrideRole)},
            {"FileEffectsRole",QString::fromUtf8(QJsonDocument(I.data(CFSModel::FileEffectsRole).toJsonObject()).toJson(QJsonDocument::Compact))},
            {"ClipboardCutRole",I.data(CFSModel::ClipboardCutRole)},{"NowPlayingRole",I.data(CFSModel::NowPlayingRole)},
            {"FlatTreeDepthRole",I.data(CFSModel::FlatTreeDepthRole)},{"attributes",I.data(CFsModelT::USR_ROLE_ATTRIBUTE)}};
    };
    Inspect->onPick_=[this,Inspect](QModelIndex I){
        if (!I.isValid() || IsThumbnailMode()) return;
        QPointer<Qtitan::GridTableColumn> C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(I.column()));
        if (!C) return;
        const auto Id=C->property("hc.columnId").toString();
        if (Id.isEmpty()) return;
        const auto Key="width."+Id;
        Inspect->controls_[Key]={"컬럼",[C]{return C?C->width():-1;},[C](QVariant N){
            if (!C) return;
            const auto Original=C->property("hc.inspector.originalWidth");
            if (!Original.isValid()) C->setProperty("hc.inspector.originalWidth",C->width());
            C->setWidth(N.toInt());
            if (Original.isValid() && C->width()==Original.toInt()) C->setProperty("hc.inspector.originalWidth",{});
        },16,4096};
        if (!C->property("hc.inspector.widthBound").toBool()) {
            C->setProperty("hc.inspector.widthBound",true);
            connect(C,&QObject::destroyed,Inspect,[Inspect,Key]{Inspect->controls_.remove(Key);});
        }
    };
#endif

    view_->beginUpdate();
    auto& BaseOpts = view_->options();
    auto& TableOpts = view_->tableOptions();
    auto& BandedOpts = view_->bandedOptions();

    BaseOpts.setShowWaitCursor( true );
    BaseOpts.setGroupsHeader( false );
    BaseOpts.setScrollBarsTransparent( true );
    BaseOpts.setMainMenuDisabled( false );              // true 이면 
    BaseOpts.setAutoCreateColumns( false );
    BaseOpts.setColumnMovingEnabled( false );
    BaseOpts.setAlternatingRowColors( false );
    BaseOpts.setScrollRowStyle( Qtitan::ScrollByPixel );
    BaseOpts.setGridLines( Qtitan::LinesNone );
    BaseOpts.setModelDecoration( true );
    BaseOpts.setModelItemsDragEnabled( false );
    BaseOpts.setRowStyle( Qtitan::GridViewOptions::RowStyleNormal );
    BaseOpts.setSelectedDecorationOpacity( 0.2 );
    BaseOpts.setSelectionPolicy( Qtitan::GridViewOptions::IgnoreSelection );
    BaseOpts.setFieldChooserEnabled( false );
    BaseOpts.setRubberBandSelection( false );
    BaseOpts.setTransparentBackground( true );
    // Theme tokens until the color scheme arrives; the old black · orange · navy showed before the first scheme.
    const auto& InitialColors = fm::style::ThemeManager::instance().colors();
    BaseOpts.setBackgroundColor( InitialColors[ fm::style::Token::Surface ] );
    BaseOpts.setSelectedBackgroundColor( InitialColors[ fm::style::Token::Sel ] );
    BaseOpts.setSelectedInverseColor( true );
    BaseOpts.setModelDecorationOpacityRole( CFsModelT::USR_ROLE_HIDDENOPACITY );
    BaseOpts.setRowAutoHeight( true );

    BaseOpts.setGroupsHeaderText( "Fdsfds" );
    BaseOpts.setColumnHeaderHints( true );
    
    BaseOpts.setFocusFollowsMouse( false );
    BaseOpts.setFocusFrameEnabled( false );
    BaseOpts.setShowFocusDecoration( true );
    BaseOpts.setKeepFocusedRow( true );
    view_->setFileManagerMode(true);
    BaseOpts.setRowFocusColor( InitialColors[ fm::style::Token::InvCur ] );
    
    BaseOpts.setDragEnabled( false );
    BaseOpts.setDropEnabled( true );
    BaseOpts.setFieldChooserEnabled( false );
    
    TableOpts.setRowsQuickSelection( false );
    TableOpts.setRowFrozenButtonVisible( false );
    TableOpts.setColumnsQuickCustomization( false );
    // Route header context events through the shared menu, including grouping.
    TableOpts.setColumnsQuickMenuVisible( false );
    
    BandedOpts.setBandsHeader( false );
    BandedOpts.setBandsQuickCustomization( false );

    view_->removeBands();
    view_->addBand( tr( "FS" ) );

    // 모든 단축키 등 해제
    for( const auto& act : view_->actions() )
    {
        ( void )act->disconnect();
        act->setShortcut( {} );
    }

    connect( view_, &Qtitan::GridViewBase::contextMenu,         this, &CGridView::oo_grid_contextMenu );
    connect( view_, &Qtitan::GridViewBase::cellClicked,         this, &CGridView::oo_grid_cellClicked );
    connect( view_, &Qtitan::GridViewBase::rowDblClicked,       this, &CGridView::oo_grid_rowDblClicked );
    connect( view_, &Qtitan::GridViewBase::focusRowChanged,     this, &CGridView::oo_grid_rowFocusChanged );
    connect( view_, &Qtitan::GridViewBase::editorStarting,      this, &CGridView::oo_grid_editorStarting );
    connect( view_, &Qtitan::GridViewBase::editorStarted,       this, &CGridView::oo_grid_editorStarted );
    connect( view_, &Qtitan::GridViewBase::editorPosting,       this, &CGridView::oo_grid_editorPosting );
    connect( view_, &Qtitan::GridViewBase::selectionChanged,    this, &CGridView::oo_grid_selectionChanged );

    view_->endUpdate();

    vbox_->setContentsMargins( 0, 9, 0, 0 );
    auto* QueryBar = new QHBoxLayout;
    columnStatus_ = new QLabel(this); columnStatus_->setObjectName("hc.columns.queryStatus"); columnStatus_->setMinimumWidth(0); columnStatus_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    auto* Stop = new QPushButton(tr("컬럼 조회 중지"), this); Stop->setObjectName("hc.columns.stop");
    auto* Resume = new QPushButton(tr("다시 조회"), this); Resume->setObjectName("hc.columns.resume");
    QueryBar->addWidget(columnStatus_, 1); QueryBar->addWidget(Stop); QueryBar->addWidget(Resume);
    // Progress overlays the header without participating in the layout or moving rows.
    auto* QueryWidget = new QWidget(grid_); QueryWidget->setObjectName("hc.columns.queryOverlay");
    QueryBar->setContentsMargins(6, 2, 6, 2);
    QueryWidget->setAutoFillBackground(true); QueryWidget->setLayout(QueryBar); QueryWidget->hide();
    networkStatusHide_.setSingleShot(true);
    networkStatusHide_.setInterval(5000);
    connect(&networkStatusHide_, &QTimer::timeout, this, [this, QueryWidget] {
        networkStatusFolded_ = true;
        columnStatusDelay_.stop();
        QueryWidget->hide();
    });
    columnStatusDelay_.setObjectName("columnStatusDelay_");
    columnStatusDelay_.setSingleShot(true); columnStatusDelay_.setInterval(ColumnStatusDelayMs);
    connect(&columnStatusDelay_, &QTimer::timeout, this, [this] {
        if (columnStatusText_.isEmpty()) return;
        // While a key is held, results wait on purpose (InputGate); that is not a slow check.
        if (hc::ui::InputGate::Busy()) { columnStatusDelay_.start(); return; }
        showColumnStatus();
    });
    presentationStack_ = new QStackedWidget(this);
    presentationStack_->addWidget(grid_);
    QueryWidget->setParent(presentationStack_); presentationStack_->installEventFilter(this);
    connect(presentationStack_, &QStackedWidget::currentChanged, this, [this, QueryWidget] { positionColumnStatus(); QueryWidget->raise(); });
    vbox_->addWidget(presentationStack_, 1);
    connect(Stop, &QPushButton::clicked, this, [this] { if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->CancelColumnQueries(); });
    connect(Resume, &QPushButton::clicked, this, [this] { if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->ResumeColumnQueries(); });
    columnSortTimer_.setObjectName("columnSortTimer_");
    columnSortTimer_.setSingleShot(true);
    connect(view_, &Qtitan::GridViewBase::sortingChanged, this, [this] {
        if (publishingDirectoryColumns_ || restoringPresentation_ || groupingProjection_) return;
        // 첫 그리기 전에 머리글 방향을 맞춘다. 모델 반영만 한 이벤트 안의 신호가 끝날 때까지 모은다.
        if (auto* Model = qobject_cast<CFSModel*>(model_)) {
            const auto Profile = shownProfile();
            const auto Previous = Model->ColumnSorts();
            const auto Fields = Model->AvailableColumns();
            QScopedValueRollback Publishing(publishingDirectoryColumns_, true);
            for (const auto& Sort : Profile.sorts_) {
                if (std::any_of(Previous.cbegin(), Previous.cend(), [&](const auto& Old) { return Old.columnId_ == Sort.columnId_; })) continue;
                for (const auto& Definition : Profile.columns_) if (Definition.id_ == Sort.columnId_) {
                    const auto First = hc::columns::InitialOrder(Definition, hc::columns::SortField(Definition, Fields));
                    if (First == Sort.order_) break;
                    for (int At = 0; At < Model->columnCount(); ++At) if (QUuid(columnAdapter_->ColumnId(At)) == Sort.columnId_) {
                        if (auto* Target = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(At))) {
                            Target->setSortOrder(First == Qt::DescendingOrder ? Qtitan::SortDescending : Qtitan::SortAscending);
                        }
                        break;
                    }
                    break;
                }
            }
        }
        columnSortTimer_.start(0);
    });
    connect(&columnSortTimer_, &QTimer::timeout, this, [this] {
        if (auto* Model = qobject_cast<CFSModel*>(model_)) {
            const auto Selected = CaptureSelection(); const auto Focus = CaptureFocus();
            const auto Scroll = CaptureScrollState();
            QScopedValueRollback GroupGuard(groupingProjection_, true);
            Model->SetColumnSorts(shownProfile().sorts_); applyGroupExpansion();
            RestoreSelection(Selected, Focus); RestoreScrollState(Scroll);
        }
    });
    setLayout( vbox_ );
    setSizePolicy( QSizePolicy( QSizePolicy::Policy::Expanding, QSizePolicy::Policy::Expanding ) );

    // Percentage/fixed widths are applied by QtitanColumnAdapter after header measurement.
    view_->bestFit( FitToHeader );
    columnAdapter_ = new QtitanColumnAdapter(this, grid_, view_);
    initializeGrouping();
    selectionKeyTimer_.setObjectName("selectionKeyTimer_");
    selectionKeyTimer_.setSingleShot(true); selectionKeyTimer_.setInterval(10);
    connect(&selectionKeyTimer_, &QTimer::timeout, this, &CGridView::drainSelectionKeys);
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) {
        if (State != Qt::ApplicationActive) {
            pendingNavigationKey_ = 0;
            finishSelectionInput();
        }
    });
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* Focus) {
        if (Focus && Focus != grid_ && !grid_->isAncestorOf(Focus)) {
            if (!thumbnails_ || (Focus != thumbnails_->listView() && !thumbnails_->listView()->isAncestorOf(Focus)))
                pendingNavigationKey_ = 0;
            finishSelectionInput();
        }
    });
    columnAdapter_->SetViewportHandlers([this] { return CaptureScrollState(); }, [this](const auto& State) { RestoreScrollState(State); });
    recordPainter_ = new ProductRecordPainter(this); view_->setRecordPainter(recordPainter_);
    selectionSummaryTimer_.setObjectName("selectionSummaryTimer_");
    selectionSummaryTimer_.setSingleShot(true);
    connect(&selectionSummaryTimer_, &QTimer::timeout, this, &CGridView::trackSelectionOrder);
    connect(&selectionSummaryTimer_, &QTimer::timeout, this, &CGridView::sigThumbnailSelectionChanged);
    iconViewportTimer_.setObjectName("iconViewportTimer_");
    iconViewportTimer_.setSingleShot(true); iconViewportTimer_.setInterval(0);
    connect(&iconViewportTimer_, &QTimer::timeout, this, &CGridView::updateIconViewport);
    connect(view_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { requestIconViewport(); });
    connect(view_->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { requestIconViewport(); });
    presentationTimer_.setObjectName("presentationTimer_");
    presentationTimer_.setSingleShot(true); presentationTimer_.setInterval(80);
    connect(&presentationTimer_, &QTimer::timeout, this, &CGridView::applyPresentation);
    columnAdapter_->SetLayoutObserver([this](const QString& Mode) {
        if (!applyingPresentation_ && !restoringPresentation_) {
            listModeOverride_ = Mode == "details" ? "one-line" : "two-line";
            nameBelowOverride_ = Mode == "name-last";
            autoInitialized_ = false; requestPresentation();
        }
    });
}

void CGridView::ensureThumbnails()
{
    if (thumbnails_) return;
    hc::startup::Span Trace("view.thumbnails");
    thumbnails_ = new fm::filelist::ThumbnailView(this); thumbnails_->setObjectName("hc.thumbnails");
    thumbnails_->listView()->setObjectName("hc.thumbnailTiles"); thumbnails_->listView()->setModelColumn(0);
    thumbnailModel_ = new ThumbnailModel(this); thumbnails_->setModel(thumbnailModel_);
    // 평면 보기 썸네일의 폴더 구획: 머리글을 누르면 그 구획을 접거나 편다.
    connect(thumbnails_, &fm::filelist::ThumbnailView::sectionToggled, this, [this](int Row) { thumbnailModel_->ToggleSection(Row); });
    thumbnailModel_->SetFlatPresentation(flatPresentation_ && flatSections_, flatPresentation_ && flatChips_, flatLeafTitles_);
    thumbnails_->setSectionsEnabled(flatPresentation_ && flatSections_);
    auto* Tiles = thumbnails_->listView(); Tiles->setItemDelegate(new ProductThumbnailDelegate(Tiles->itemDelegate(), this, Tiles));
#ifdef HC_INSPECTOR_ENABLED
    auto* Inspect=hc::inspector::GridAdapter::Find(this);
    const auto GridCells=Inspect->cells_;
    Inspect->cells_=[this,Tiles,GridCells](QWidget* Top){
        if (!IsThumbnailMode()) return GridCells(Top);
        hc::inspector::GridAdapter::Cells Out;
        const auto Area=Tiles->viewport()->rect();
        QSet<int> Seen;
        for (int Y=0;Y<Area.height();Y+=12) for (int X=0;X<Area.width();X+=12) {
            const auto I=Tiles->indexAt({X,Y});
            if (!I.isValid() || Seen.contains(I.row())) continue;
            Seen.insert(I.row());
            Out.append({Tiles->visualRect(I).translated(Top->mapFromGlobal(Tiles->viewport()->mapToGlobal(QPoint()))),QPersistentModelIndex(I)});
        }
        return Out;
    };
    Inspect->controls_["tileSpacing"]={"썸네일",[Tiles]{return Tiles->spacing();},[Tiles](QVariant N){Tiles->setSpacing(N.toInt());},0,64};
    for (bool Width:{false,true}) {
        Inspect->controls_[Width?"tileWidth":"tileHeight"]={"썸네일",[Tiles,Width]{
            return Width?Tiles->gridSize().width():Tiles->gridSize().height();
        },[Tiles,Width](QVariant N){
            auto Size=Tiles->gridSize();
            if (Width) Size.setWidth(N.toInt()); else Size.setHeight(N.toInt());
            Tiles->setGridSize(Size);
        },32,1024};
    }
    Inspect->hit_ = [this,Tiles](QPoint Global) {
        if (IsThumbnailMode()) return Tiles->indexAt(Tiles->viewport()->mapFromGlobal(Global));
        const auto Hit = grid_->hitInfo(grid_->viewport()->mapFromGlobal(Global));
        return Hit.info()==Qtitan::GridHitInfo::Cell ? Hit.modelIndex() : QModelIndex();
    };
#endif
    thumbnails_->listView()->installEventFilter(this);
    thumbnails_->listView()->viewport()->installEventFilter(this);
    thumbnails_->listView()->setDragEnabled(false);
    thumbnails_->listView()->setAcceptDrops(true);
    thumbnails_->listView()->viewport()->setAcceptDrops(true);
    presentationStack_->addWidget(thumbnails_);
    connect(thumbnails_, &fm::filelist::ThumbnailView::paneActivated, this, &CViewT::sig_NotifyViewActivated);
    connect(thumbnails_, &fm::filelist::ThumbnailView::cursorRowChanged, this, [this](int Row) {
        if (syncingThumbnailCursor_ || Row < 0 || !IsThumbnailMode()) return;
        const auto NativeRow = view_->getRow(thumbnailModel_->SourceIndex(Row));
        if (NativeRow.isValid()) view_->setFocusedRowIndex(NativeRow.rowIndex());
    });
    connect(view_, &Qtitan::GridViewBase::focusRowChanged, this, [this] { SyncThumbnailCursor(); });
    connect(view_, &Qtitan::GridViewBase::selectionChanged, thumbnailModel_, &ThumbnailModel::Repaint);
    connect(view_, &Qtitan::GridViewBase::sortingChanged, thumbnailModel_, &ThumbnailModel::Schedule);
    connect(thumbnails_, &fm::filelist::ThumbnailView::activated, this, [this](const QModelIndex& Index) {
        QKeyEvent Event(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        TyStCommandMgr::GetInstance()->ProcessKeyPressEvent(this, &Event, thumbnailModel_->SourceIndex(Index.row()));
    });
    connect(thumbnails_, &fm::filelist::ThumbnailView::upRequested, this, [this] {
        if (flatPresentation_) { emit sigFlatExitRequested(); return; }
        QKeyEvent Event(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        auto* Commands = TyStCommandMgr::GetInstance();
        if (!Commands->ProcessKeyPressEvent(this, &Event, retrieveCursorIndex()) && Commands->Bridge())
            Commands->Bridge()->ExecuteFrom(this, "hc.navigate.parent", retrieveCursorIndex());
    });
    connect(thumbnails_, &fm::filelist::ThumbnailView::sizeChanged, this, [this](int Size) {
        thumbnailSizeOverride_ = Size; emit sigViewSettingsChanged(); requestPresentation();
    });
    connect(thumbnails_->listView()->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (!IsThumbnailMode()) return;
        // Reprioritize a new viewport: cached images survive; obsolete queued
        // extraction and running results are discarded before new tiles paint.
        thumbnailModel_->Provider()->CancelRequests();
        thumbnails_->listView()->viewport()->update();
    });
    thumbnails_->listView()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(thumbnails_->listView(), &QWidget::customContextMenuRequested, this, [this](const QPoint& Point) {
        if (suppressMouseContextMenu_) return;
        const auto Tile = thumbnails_->listView()->indexAt(Point);
        if (Tile.isValid()) thumbnails_->setCursorRow(Tile.row());
        const bool Shift = (contextGlobal_.isNull() ? QGuiApplication::keyboardModifiers() : contextModifiers_).testFlag(Qt::ShiftModifier);
        contextGlobal_ = thumbnails_->listView()->viewport()->mapToGlobal(Point);
        ShowContextMenu(Tile.isValid() ? thumbnailModel_->SourceIndex(Tile.row()) : QModelIndex{}, MenuOrigin::Mouse, RightClickOpensShellMenu() != Shift);
    });
    thumbnails_->setFont(thumbnailFont_);
    thumbnails_->listView()->setPalette(QApplication::palette());
    thumbnails_->setPaneActive(panelActive_);
    thumbnailModel_->Bind(proxy_ ? static_cast<QAbstractItemModel*>(proxy_) : model_);
    if (thumbnailModel_) thumbnailModel_->SetEnabled(false);
}
ThumbnailModel* CGridView::Thumbnails() const
{
    const_cast<CGridView*>(this)->ensureThumbnails(); return thumbnailModel_;
}

CGridView::~CGridView()
{
    CancelQuickFind();
    pendingSelectionKeys_.clear(); selectionHeldKey_ = 0;
    if (auto* Native = qobject_cast<CFSModel*>(model_)) Native->SetSelectionInputActive(false);
    presentationTimer_.stop();
    automaticColumnsStop_.request_stop();
    if (thumbnailModel_) thumbnailModel_->SetEnabled(false);
    view_->setRecordPainter(nullptr); delete recordPainter_;
}
void CGridView::CancelQuickFind()
{
    ++quickFindGeneration_;
    disconnect(quickFindPageConnection_); quickFindPageConnection_ = {};
}

void CGridView::MoveQuickFindCursor(const QString& Query, const QString& Match, int Direction)
{
    CancelQuickFind();
    pendingSelectionKeys_.clear(); selectionHeldKey_ = 0;
    if (auto* Native = qobject_cast<CFSModel*>(model_)) Native->SetSelectionInputActive(false);
    QPointer<CFSModel> Native = qobject_cast<CFSModel*>(model_);
    if (!Native || Query.isEmpty()) return;
    const auto Request = quickFindGeneration_;
    if (Native->IsLoading() || Native->IsPageLoading()) {
        quickFindPageConnection_ = connect(Native, &CFSModel::PageChanged, this, [this, Native, Request, Query, Match, Direction] {
            // Selection restoration follows the snapshot notification. Move
            // afterwards so it cannot overwrite the requested search cursor.
            QTimer::singleShot(0, this, [this, Native, Request, Query, Match, Direction] {
                if (Request == quickFindGeneration_ && Native && Native == model_ && !Native->IsLoading() && !Native->IsPageLoading())
                    MoveQuickFindCursor(Query, Match, Direction);
            });
        });
        return;
    }
    {
        const int Count = view_->getRowCount(); if (!Count) return;
        const int Current = view_->focusedRowIndex();
        const int Start = !Direction ? 0 : Current < 0 ? (Direction > 0 ? 0 : Count - 1) : (Current + (Direction > 0 ? 1 : Count - 1)) % Count;
        for (int Step = 0; Step < Count; ++Step) {
            const int Row = (Start + (Direction < 0 ? Count - Step : Step)) % Count;
            const auto ItemRow = view_->getRow(Row);
            if (ItemRow.type() != Qtitan::GridRow::DataRow) continue;
            const auto Visible = ItemRow.modelIndex(0);
            const auto Source = proxy_ ? proxy_->mapToSource(Visible) : Visible;
            const auto Item = Native->GetFileInfo(Source);
            if (!Item || !Item->storageEntry_ || !hc::quickfind::Matches(QString::fromStdString(Item->storageEntry_->name_), Query, Match)) continue;
            view_->setFocusedRowIndex(Row); view_->scrollToIndex(Visible, false); return;
        }
        return;
    }
}

bool CGridView::IsThumbnailMode() const { return thumbnails_ && presentationStack_ && presentationStack_->currentWidget() == thumbnails_; }
void CGridView::SetNowPlayingAnimated(bool On)
{
    // Windows의 "애니메이션 효과"는 따르지 않는다. 원격 데스크톱 세션은 사용자 선택과 무관하게 이를 꺼서
    // 시안 B안이 정지 막대로 보였다. 움직임을 원하지 않으면 오디오 설정의 확인란으로 끈다(On=false).
    if (On) { if (!nowPlayingTimer_.isActive()) nowPlayingTimer_.start(); }
    else if (nowPlayingTimer_.isActive()) { nowPlayingTimer_.stop(); grid_->viewport()->update(); }
}
bool CGridView::NowPlayingAnimating() const
{
    // 창이 비활성·최소화이면 정지된 막대로 그린다.
    const auto* Window = window();
    return nowPlayingTimer_.isActive() && isVisible() && Window && Window->isActiveWindow() && !Window->isMinimized();
}
void CGridView::SetRuleTargets(const QString& Root,const QStringList& Paths)
{
    if (ruleGaps_.isEmpty() && Paths.isEmpty()) return;
    for (const auto& Gap : std::as_const(ruleGaps_)) delete Gap.layer_;
    ruleGaps_.clear();
    recordPainter_->trailingSpace=nullptr;
    QMap<QString,int> Groups;
    if (!Root.isEmpty() && !IsThumbnailMode()) for (const auto& Path : Paths) {
        auto Relative=QDir(Root).relativeFilePath(QDir::cleanPath(Path));
        if (QDir::isAbsolutePath(Relative) || Relative==".." || Relative.startsWith("../")) continue;
        const auto Folder=Relative.contains('/') ? Relative.section('/',0,-2) : Relative;
        ++Groups[Folder];
    }
    const int Count=view_->getRowCount();
    if (!Groups.isEmpty()) {
        QHash<QString,int> Anchors;
        for (auto I=Groups.cbegin(); I!=Groups.cend(); ++I) Anchors.insert(I.key().section('/',0,0).toCaseFolded(),Count-1);
        if (auto* Native=qobject_cast<CFSModel*>(model_)) {
            const auto Location=Native->WorkspaceLocation();
            for (auto I=Anchors.begin(); I!=Anchors.end(); ++I) {
                hc::storage::EntrySnapshot Child;
                Child.locator_=Location;
                Child.locator_.root_=QDir::toNativeSeparators(QDir(Root).filePath(I.key())).toStdString();
                const auto Src=Native->IndexForSelectionKey(hc::workspace::SelectionKey(Child));
                const auto Visible=proxy_ ? proxy_->mapFromSource(Src) : Src;
                if (!Visible.isValid()) continue;
                const auto Row=view_->getRow(Visible);
                if (Row.isValid()) I.value()=Row.rowIndex();
            }
            // Persistent file IDs and small non-indexed listings do not use
            // location keys. Look up unresolved folders in a single pass.
            QSet<QString> Missing;
            for (auto I=Anchors.cbegin(); I!=Anchors.cend(); ++I)
                if (I.value()==Count-1) Missing.insert(I.key());
            for (int I=0; I<Native->rowCount() && !Missing.isEmpty(); ++I) {
                const auto Src=Native->index(I,0);
                const auto Key=Native->GetName(Src).toCaseFolded();
                if (!Missing.contains(Key)) continue;
                const auto File=Native->GetFileInfo(Src);
                if (!File || !(File->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) continue;
                Missing.remove(Key);
                const auto Visible=proxy_ ? proxy_->mapFromSource(Src) : Src;
                if (!Visible.isValid()) continue;
                const auto Row=view_->getRow(Visible);
                if (Row.isValid()) Anchors[Key]=Row.rowIndex();
            }
        }
        const int Height=qMax(22,grid_->fontMetrics().height()+5);
        for (auto I=Groups.cbegin(); I!=Groups.cend(); ++I) {
            const int Anchor=Anchors.value(I.key().section('/',0,0).toCaseFolded());
            auto& Gap=ruleGaps_[Anchor];
            Gap.height_+=Height;
            Gap.rows_.append({QDir::toNativeSeparators(I.key()),I.value()});
        }
        for (auto I=ruleGaps_.begin(); I!=ruleGaps_.end(); ++I) {
            auto* Layer=new QWidget(grid_->viewport());
            Layer->setObjectName("hc.rule.targets");
            Layer->setProperty("hc.anchor",I.key());
            Layer->setAttribute(Qt::WA_TransparentForMouseEvents);
            Layer->setFocusPolicy(Qt::NoFocus);
            Layer->setFont(grid_->font());
            Layer->installEventFilter(this);
            I->layer_=Layer;
        }
        recordPainter_->trailingSpace=&ProductRecordPainter::spacing;
    }
    auto* Layout=BaseView()->layout();
    Layout->resetAutoHeightMode();
    Layout->updateLayout();
    Layout->getModelHeight();
    Layout->updateRows(true);
    positionRuleTargets();
    grid_->viewport()->update();
}

void CGridView::positionRuleTargets()
{
    if (ruleGaps_.isEmpty()) return;
    auto* Layout=BaseView()->layout();
    const int Count=view_->getRowCount();
    const int Total=Layout->getModelHeight();
    const auto Origin=grid_->viewport()->mapFromGlobal(ListContentTopLeft());
    const int Scroll=view_->verticalScrollBar()->value();
    const QRect Area(Origin,Layout->rowsPanel()->boundedRect().size());
    for (auto I=ruleGaps_.begin(); I!=ruleGaps_.end(); ++I) {
        const int End=I.key()+1<Count?Layout->getRowScrollPos(I.key()+1):Total;
        const int Y=I.key()<0?Origin.y():Origin.y()+End-I->height_-Scroll;
        const QRect Bounds(Origin.x(),Y,Area.width(),I->height_);
        const auto Visible=Bounds.intersected(Area);
        I->layer_->setVisible(!Visible.isEmpty());
        if (Visible.isEmpty()) continue;
        I->layer_->setGeometry(Visible);
        if (I->layer_->property("hc.offset").toInt()!=Visible.top()-Y) {
            I->layer_->setProperty("hc.offset",Visible.top()-Y);
            I->layer_->update();
        }
    }
}

QPoint CGridView::ListContentTopLeft() const
{
    if (IsThumbnailMode()) return thumbnails_->listView()->viewport()->mapToGlobal(QPoint());
    // The rows panel starts immediately below the column headers, even when scrolled or empty.
    const auto* Rows = BaseView()->layout()->rowsPanel();
    return Rows->mapToGlobal(Rows->boundedRect().topLeft());
}
void CGridView::SyncThumbnailCursor()
{
    if (syncingThumbnailCursor_ || !IsThumbnailMode()) return;
    const auto Focus = view_->focusedRow().modelIndex(0);
    for (int Row = 0; Row < thumbnailModel_->rowCount(); ++Row)
        if (thumbnailModel_->SourceIndex(Row) == Focus) {
            if (thumbnails_->cursorRow() != Row) {
                QScopedValueRollback Guard(syncingThumbnailCursor_, true); thumbnails_->setCursorRow(Row);
            }
            break;
        }
}
void CGridView::ClearThumbnailCache() { if (thumbnailModel_) thumbnailModel_->ClearCache(); }
void CGridView::hideEvent(QHideEvent* Event)
{
    CancelRename();
    if (thumbnailModel_) thumbnailModel_->SetEnabled(false);
    if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->SetIconViewport({}, false);
    CViewT::hideEvent(Event);
}
void CGridView::showEvent(QShowEvent* Event)
{
    window()->setProperty("hc.navigationWindow", true);
    CViewT::showEvent(Event); requestPresentation(); requestIconViewport();
}
void CGridView::applyThumbnailPresentation()
{
    const auto Settings = hc::ui::ReadThumbnailSettings(hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["thumbnails"].toObject());
    const bool Automatic = !everythingPresentation_ && ListMode() == "auto" && Settings.autoSwitch_;
    if (!thumbnails_ && (everythingPresentation_ || (ListMode() != "thumbnails" && !Automatic))) return;
    ensureThumbnails(); thumbnailModel_->Apply(Settings);
    if (ListMode() == "thumbnails" || Automatic) thumbnailModel_->Rebuild();
    const auto Percent = Automatic ? thumbnailModel_->TargetPercent() : 0.0;
    const bool Show = !everythingPresentation_ && (ListMode() == "thumbnails" || (Automatic && Percent >= Settings.autoPercent_));
    const bool Changed = Show != IsThumbnailMode();
    const bool HadFocus = grid_->hasFocus() || grid_->viewport()->hasFocus() || thumbnails_->listView()->hasFocus();
    auto Appearance = Settings.appearance_;
    if (thumbnailSizeOverride_) Appearance.size = *thumbnailSizeOverride_;
    const auto Caption = fm::filelist::ThumbnailPainter::measureCaption(Appearance, thumbnailFont_, captionBase_);
    if (Appearance.nameLines == 0) Appearance.nameLines = thumbnailModel_->FullNameLines(Appearance.tileWidth() - 20, Caption);
    Appearance.invertCursor = listAppearance_.invertCursor; Appearance.invertSelection = listAppearance_.invertSelection;
    Appearance.secondaryLine = flatPresentation_ && flatChips_;
    thumbnails_->setAppearance(Appearance); thumbnails_->setPaneActive(panelActive_);
    const auto Profile = shownProfile(); QStringList Sorts;
    for (const auto& Sort : Profile.sorts_) for (const auto& Column : Profile.columns_)
        if (Column.id_ == Sort.columnId_) Sorts.append(Column.title_ + (Sort.order_ == Qt::AscendingOrder ? " ↑" : " ↓"));
    thumbnails_->setSortText(Sorts.isEmpty() ? tr("모델 순서") : Sorts.join(" · "));
    presentationStack_->setCurrentWidget(Show ? static_cast<QWidget*>(thumbnails_) : grid_);
    if (Changed) groupingTimer_.start(0);
    thumbnailModel_->SetEnabled(Show && isVisible());
    setProperty("hc.thumbnailTargetPercent", Percent); SyncThumbnailCursor();
    if (Changed) {
        if (HadFocus) EnsureKeyboardFocusOnView();
        emit sigListPresentationChanged();
    }
}
bool CGridView::IsTwoLine() const { return columnAdapter_ && columnAdapter_->LayoutMode() != "details"; }
int CGridView::ListIconSize() const
{
    return hc::view::ListIconSize(recordGeometry_.pitch - recordGeometry_.gap, recordGeometry_.twoLine);
}
int CGridView::TwoLineTextIndent() const { return ListIconSize() + hc::view::ListIconTextGap(true); }
QString CGridView::ListMode() const
{
    if (everythingPresentation_) return "two-line";
    return listModeOverride_.isEmpty() ? hc::ui::ReadFilePanelSettings(
        hc::settings::AppSettings().Read(hc::settings::Section::General).toObject().value("filePanel").toObject()).mode_ : listModeOverride_;
}
bool CGridView::SetListMode(const QString& Mode)
{
    if (everythingPresentation_) return Mode == "two-line";
    if (!hc::ui::ListModes.contains(Mode) || !columnAdapter_->Writable() || !unsupportedPresentation_.isEmpty()) return false;
    listModeOverride_ = Mode == "inherit" ? QString{} : Mode;
    nameBelowOverride_.reset(); autoInitialized_ = false;
    applyPresentation(); emit sigListPresentationChanged(); emit sigViewSettingsChanged();
    return true;
}
void CGridView::SetEverythingPresentation(bool Enabled)
{
    if (everythingPresentation_ == Enabled) return;
    everythingPresentation_ = Enabled;
    view_->options().setShowWaitCursor(!Enabled);
    requestPresentation(); emit sigListPresentationChanged();
}
void CGridView::SetFlatPresentation(bool Enabled)
{
    if (flatPresentation_ == Enabled) return;
    flatPresentation_ = Enabled; grid_->viewport()->update();
    if (renameEditor_) positionRenameEditor();
}
QJsonObject CGridView::capturePresentation() const
{
    if (!unsupportedPresentation_.isEmpty()) return unsupportedPresentation_;
    QJsonObject Result{{"version", 1}, {"mode", ListModeOverride()}};
    if (nameBelowOverride_) Result["nameBelow"] = *nameBelowOverride_;
    if (thumbnailSizeOverride_) Result["thumbnailSize"] = *thumbnailSizeOverride_;
    return Result;
}
void CGridView::restorePresentation(const QJsonObject& View)
{
    unsupportedPresentation_ = {}; thumbnailSizeOverride_.reset(); listModeOverride_.clear(); nameBelowOverride_.reset(); autoInitialized_ = false;
    const auto Value = View.value("listPresentation").toObject();
    if (!Value.isEmpty()) {
        if (Value.value("version") != QJsonValue(1) || !hc::ui::ListModes.contains(Value.value("mode").toString()) ||
            (Value.contains("nameBelow") && !Value.value("nameBelow").isBool())) unsupportedPresentation_ = Value;
        else {
            listModeOverride_ = Value.value("mode").toString() == "inherit" ? QString{} : Value.value("mode").toString();
            if (Value.contains("nameBelow")) nameBelowOverride_ = Value.value("nameBelow").toBool();
            const int Size = Value.value("thumbnailSize").toInt();
            if (Size == 64 || Size == 96 || Size == 160 || Size == 256) thumbnailSizeOverride_ = Size;
        }
    } else if (View.contains(hc::columns::WorkspaceKey)) {
        // Older workspaces persisted a resolved layout. Keep that manual choice.
        const auto Mode = columnAdapter_->LayoutMode();
        listModeOverride_ = Mode == "details" ? "one-line" : "two-line";
        nameBelowOverride_ = Mode == "name-last";
    }
    requestPresentation();
}
void CGridView::requestIconViewport()
{
    if (!iconViewportTimer_.isActive()) iconViewportTimer_.start();
}
QModelIndexList CGridView::VisibleSourceRows(int Overscan) const
{
    QModelIndexList Entries;if(!isVisible()||!view_||!model_)return Entries;
    if(IsThumbnailMode()){
        auto* List=thumbnails_->listView();const auto Area=List->viewport()->rect();
        int Low = 0, High = thumbnailModel_->rowCount();
        while (Low < High) {
            const int Middle = (Low + High) / 2;
            if (List->visualRect(thumbnailModel_->index(Middle, 0)).bottom() < Area.top()) Low = Middle + 1;
            else High = Middle;
        }
        for(int Row=Low;Row<thumbnailModel_->rowCount();++Row){
            const auto Rect = List->visualRect(thumbnailModel_->index(Row, 0));
            if (Rect.top() > Area.bottom()) break;
            if(!Rect.intersects(Area))continue;
            auto Index=thumbnailModel_->SourceIndex(Row);if(proxy_&&Index.model()==proxy_)Index=proxy_->mapToSource(Index);
            if(Index.isValid())Entries.append(Index);
        }
        return Entries;
    }
    if (!Overscan) {
        // Group headers and pinned rows have separate layout coordinates.
        // Read the actual cell rectangles instead of treating all rows as
        // one continuous scroll range.
        const auto Area = grid_->viewport()->rect();
        for (const auto& Hit : grid_->hitInfoAll()) {
            if (Hit.info() != Qtitan::GridHitInfo::Cell || !Hit.rect().intersects(Area)
                || Hit.row().type() != Qtitan::GridRow::DataRow) continue;
            auto Index = Hit.row().modelIndex(0);
            if (proxy_) Index = proxy_->mapToSource(Index);
            if (Index.isValid() && !Entries.contains(Index)) Entries.append(Index);
        }
        return Entries;
    }
    auto* Layout=static_cast<Qtitan::GridViewBase*>(view_)->layout();const int Count=view_->getRowCount();if(!Count)return Entries;
    const int Scroll=view_->verticalScrollBar()->value(),Height=std::max(1,Layout->rowsPanel()->boundedRect().height());
    const auto Position=[&](int Y){int Low=0,High=Count;while(Low+1<High){int Mid=(Low+High)/2;if(Layout->getRowScrollPos(Mid)<=Y)Low=Mid;else High=Mid;}return Low;};
    const int First=Position(std::max(0,Scroll-Overscan*Height)),Last=Position(Scroll+(1+Overscan)*Height);
    for(int At=First;At<=Last;++At){if(!Overscan&&Layout->getRowScrollPos(At)>=Scroll+Height)continue;const auto Row=view_->getRow(At);if(!Row.isValid()||Row.type()!=Qtitan::GridRow::DataRow)continue;
        auto Index=Row.modelIndex(0);if(proxy_)Index=proxy_->mapToSource(Index);if(Index.isValid())Entries.append(Index);}
    return Entries;
}
QModelIndexList CGridView::AheadSourceRows(int Screens) const
{
    // Rows partly visible at the bottom edge are returned too; callers treat the visible set first.
    QModelIndexList Entries; if (!isVisible() || !view_ || !model_ || Screens <= 0) return Entries;
    const auto Append = [&](QModelIndex Index) {
        if (proxy_ && Index.model() == proxy_) Index = proxy_->mapToSource(Index);
        if (Index.isValid()) Entries.append(Index);
    };
    if (IsThumbnailMode()) {
        auto* List = thumbnails_->listView(); const auto Area = List->viewport()->rect();
        const int Count = thumbnailModel_->rowCount(), Limit = Area.bottom() + Screens * std::max(1, Area.height());
        int Low = 0, High = Count;
        while (Low < High) {
            const int Middle = (Low + High) / 2;
            if (List->visualRect(thumbnailModel_->index(Middle, 0)).bottom() <= Area.bottom()) Low = Middle + 1;
            else High = Middle;
        }
        for (int Row = Low; Row < Count && Entries.size() < 1024; ++Row) {
            if (List->visualRect(thumbnailModel_->index(Row, 0)).top() > Limit) break;
            Append(thumbnailModel_->SourceIndex(Row));
        }
        return Entries;
    }
    auto* Layout = static_cast<Qtitan::GridViewBase*>(view_)->layout(); const int Count = view_->getRowCount(); if (!Count) return Entries;
    const int Scroll = view_->verticalScrollBar()->value(), Height = std::max(1, Layout->rowsPanel()->boundedRect().height());
    const auto Position = [&](int Y) { int Low = 0, High = Count; while (Low + 1 < High) { const int Mid = (Low + High) / 2; if (Layout->getRowScrollPos(Mid) <= Y) Low = Mid; else High = Mid; } return Low; };
    const int Last = Position(Scroll + (1 + Screens) * Height);
    for (int At = Position(Scroll + Height); At <= Last && Entries.size() < 1024; ++At) {
        const auto Row = view_->getRow(At); if (!Row.isValid() || Row.type() != Qtitan::GridRow::DataRow) continue;
        Append(Row.modelIndex(0));
    }
    return Entries;
}
void CGridView::updateIconViewport()
{
    hc::startup::Span InputTrace("input.commander.viewport");
    auto* Model = qobject_cast<CFSModel*>(model_); if (!Model || !view_) return;
    // Design 6.3: slow rule values are asked for up to two screens below the viewport.
    Model->SetFileColorViewport(VisibleSourceRows(), isVisible() && panelActive_, Model->HasSlowFileRuleFields() ? AheadSourceRows(2) : QModelIndexList{});
    if (!isVisible() || IsThumbnailMode()) { Model->SetIconViewport({}, false); return; }
    auto* Layout = static_cast<Qtitan::GridViewBase*>(view_)->layout(); const int Count = view_->getRowCount();
    if (!Count) { Model->SetIconViewport({}, true); return; }
    const int Scroll = view_->verticalScrollBar()->value();
    const int Height = std::max(1, grid_->viewport()->height());
    const auto Position = [&](int Y) {
        int Low = 0, High = Count;
        while (Low + 1 < High) { const int Middle = (Low + High) / 2; if (Layout->getRowScrollPos(Middle) <= Y) Low = Middle; else High = Middle; }
        return Low;
    };
    const int First = Position(Scroll), Last = Position(Scroll + Height);
    QModelIndexList Entries;
    const auto Append = [&](int Begin, int End) {
        for (int At = Begin; At <= End && Entries.size() < 1024; ++At) {
            const auto Row = view_->getRow(At); if (!Row.isValid() || Row.type() != Qtitan::GridRow::DataRow) continue;
            auto Index = Row.modelIndex(0); if (proxy_) Index = proxy_->mapToSource(Index);
            if (Index.isValid()) Entries.append(Index);
        }
    };
    Append(First, Last); Append(Last + 1, std::min(Count - 1, Position(Scroll + 2 * Height)));
    Append(Position(std::max(0, Scroll - Height)), First - 1);
    Model->SetIconViewport(Entries, true);
}
void CGridView::RecordStartupPaint(const QModelIndex& Input,int Part)
{
    if(!hc::startup::Enabled()||hc::startup::Data().done_)return;
    auto* Model=qobject_cast<CFSModel*>(model_);if(!Model)return;
    auto Index=Input;if(proxy_&&Index.model()==proxy_)Index=proxy_->mapToSource(Index);
    if(!Index.isValid()||Index.model()!=Model||!Model->AreFileColorsReady({Index}))return;
    auto& Paint=startupPaints_[Index.row()];const auto Focus=CaptureFocus();
    if(Paint.directory_!=Model->DirectoryGeneration()||Paint.rules_!=Model->FileRuleGeneration()
        ||(Paint.focus_!=Focus&&(sourceSelectionKey(Index)==Focus||sourceSelectionKey(Index)==startupInputFocus_)))Paint={};
    Paint.focus_=Focus;Paint.directory_=Model->DirectoryGeneration();Paint.rules_=Model->FileRuleGeneration();Paint.parts_|=Part;
    if(hc::startup::Detail())hc::startup::Record("row.paint",{{"row",Index.row()},{"parts",Paint.parts_},{"focus",Focus},{"foreground",Index.data(Qt::ForegroundRole).value<QColor>().name()},{"background",Index.data(Qt::BackgroundRole).value<QColor>().name()}});
}
void CGridView::StartupPaintCompleted()
{
    if(!hc::startup::Enabled()||hc::startup::Data().done_){startupTraceTimer_.stop();return;}
    auto* Model=qobject_cast<CFSModel*>(model_);const auto Focus=CaptureFocus();
    if(!Model||!isVisible()||!panelActive_||Model->IsLoading()||Model->IsPageLoading()||Model->HasPlaceholder()||Model->LastNavigationError()
        ||presentationTimer_.isActive()||groupingTimer_.isActive()||QApplication::activeModalWidget()||QApplication::activePopupWidget())return;
    const auto Rows=VisibleSourceRows();if(Rows.isEmpty()||!Model->AreFileColorsReady(Rows))return;
    for(const auto& Index:Rows){const auto Paint=startupPaints_.value(Index.row());
        if(Paint.parts_!=7||Paint.directory_!=Model->DirectoryGeneration()||Paint.rules_!=Model->FileRuleGeneration())return;
        // Only the previous and current cursor rows require repaint on navigation.
        if((sourceSelectionKey(Index)==Focus||(startupInput_&&sourceSelectionKey(Index)==startupInputFocus_)) && Paint.focus_!=Focus)return;
    }
    auto* FocusWidget=QApplication::focusWidget();
    QJsonObject Evidence{{"rows",Rows.size()},{"focus",Focus}};
    if (hc::startup::Detail()) {
        Evidence["focusClass"] = FocusWidget ? FocusWidget->metaObject()->className() : "none";
        Evidence["focusObject"] = FocusWidget ? FocusWidget->objectName() : QString{};
        Evidence["foreground"] = QString::number(quintptr(GetForegroundWindow()));
        Evidence["window"] = QString::number(quintptr(window()->winId()));
    }
    hc::startup::Record("colors.uiPaint", Evidence);
    if(GetForegroundWindow()!=reinterpret_cast<HWND>(window()->winId())||!FocusWidget||!(FocusWidget==this||isAncestorOf(FocusWidget)))return;
    if(!hc::startup::Data().ready_)hc::startup::Ready({{"focus",Focus},{"rows",Rows.size()},{"hwnd",QString::number(quintptr(window()->winId()))}});
    if(startupInput_&&Focus!=startupInputFocus_)hc::startup::Used({{"focus",Focus},{"rows",Rows.size()}});
}
void CGridView::requestPresentation()
{
    requestIconViewport();
    if (!presentationTimer_.isActive()) presentationTimer_.start();
}
void CGridView::applyPresentation()
{
    if (hc::ui::InputGate::Busy()) { presentationTimer_.start(80); return; }
    hc::startup::Span InputTrace("input.commander.presentation");
    requestAutomaticColumns();
    if (!columnAdapter_ || !model_ || !isVisible()) return;
    if (IsEditing()) { presentationTimer_.start(150); return; }
    applyThumbnailPresentation();
    const auto Settings = hc::ui::ReadFilePanelSettings(
        hc::settings::AppSettings().Read(hc::settings::Section::General).toObject().value("filePanel").toObject());
    auto Appearance = Settings.appearance_;
    Appearance.invertCursor = listAppearance_.invertCursor; Appearance.invertSelection = listAppearance_.invertSelection;
    if (nameBelowOverride_) Appearance.nameBelow = *nameBelowOverride_;
    if (everythingPresentation_) Appearance.nameBelow = true;
    Appearance.fontPx = QFontMetrics(grid_->font()).height() > 0
        ? (grid_->font().pixelSize() > 0 ? grid_->font().pixelSize() : qRound(grid_->font().pointSizeF() * logicalDpiY() / 72.0)) : 13;
    const auto Location = model_->property("hc.snapshotLocation").toString();
    if (autoLocation_ != Location) { autoLocation_ = Location; autoInitialized_ = false; }
    bool Two = ListMode() == "two-line";
    const int Available = columnAdapter_->AvailableWidth();
    if (!Available) return;
    if (ListMode() == "auto") {
        const auto* Source = proxy_ ? static_cast<QAbstractItemModel*>(proxy_) : static_cast<QAbstractItemModel*>(model_);
        if (!nameSamplesValid_ || nameSampleFont_ != grid_->font() || nameSampleDpi_ != grid_->logicalDpiY()
            || nameSampleRatio_ != grid_->devicePixelRatioF()) {
            nameSampleFont_ = grid_->font();
            nameSampleDpi_ = grid_->logicalDpiY();
            nameSampleRatio_ = grid_->devicePixelRatioF();
            const QFontMetrics Metrics(nameSampleFont_, grid_);
            const int Rows = Source->rowCount(), Count = std::min(Rows, 2048);
            nameSampleWidths_.clear();
            nameSampleWidths_.reserve(Count);
            for (int Sample = 0; Sample < Count; ++Sample) {
                const auto Text = Source->index(int(qint64(Sample) * Rows / Count), 0).data().toString();
                if (Text != "..") nameSampleWidths_.append(Metrics.horizontalAdvance(Text));
            }
            std::sort(nameSampleWidths_.begin(), nameSampleWidths_.end());
            nameSamplesValid_ = true;
        }
        const int NameWidth = std::max(0, columnAdapter_->OneLineNameWidth(Available) - 38);
        const auto End = nameSampleWidths_.cend();
        const auto Clipped = End - std::upper_bound(nameSampleWidths_.cbegin(), End, NameWidth);
        const double Percent = nameSampleWidths_.isEmpty() ? 0 : 100.0 * Clipped / nameSampleWidths_.size();
        Two = fm::filelist::ResolveAutoTwoLine(Available, Percent, Appearance.autoWidth, Appearance.autoPercent, autoTwoLine_, autoInitialized_);
        autoInitialized_ = true; autoTwoLine_ = Two;
        setProperty("hc.autoClippedPercent", Percent);
    }
    if (!unsupportedPresentation_.isEmpty() || !columnAdapter_->Writable()) {
        Two = IsTwoLine(); Appearance.nameBelow = columnAdapter_->LayoutMode() == "name-last";
    }
    const auto NewMode = Two ? (Appearance.nameBelow ? "name-last" : "name-first") : "details";
    const auto NewGeometry = fm::filelist::detail::RecordGeometry::make(recordColors_.design(), Two, Appearance);
    const bool Changed = columnAdapter_->LayoutMode() != NewMode || recordGeometry_.pitch != NewGeometry.pitch ||
        recordGeometry_.nameBelow != NewGeometry.nameBelow;
    const auto Anchor = Changed ? columnAdapter_->CaptureViewport() : QtitanColumnAdapter::ViewportAnchor{};
    QScopedValueRollback Guard(applyingPresentation_, true);
    if (unsupportedPresentation_.isEmpty() && columnAdapter_->Writable() && columnAdapter_->LayoutMode() != NewMode)
        columnAdapter_->SetLayoutMode(NewMode);
    if (auto* Native = qobject_cast<CFSModel*>(model_))
        Native->SetColumnLayoutMode(columnAdapter_->Profile().mode_);
    listAppearance_ = Appearance; recordGeometry_ = NewGeometry;
    columnAdapter_->SetTextPadding(16 + 2 * recordGeometry_.sideMargin, Two ? TwoLineTextIndent() : 0);
    // Load icons at the drawn size so 48–128 px icons are not upscaled from 16 px.
    if (auto* Native = qobject_cast<CFSModel*>(model_))
        Native->SetIconPixels(qCeil(ListIconSize() * grid_->devicePixelRatioF()));
    view_->beginUpdate();
    view_->options().setRowAutoHeight(false);
    // Qtitan의 setCellHeight는 같은 값이어도 레이아웃 갱신을 요청한다. 그러면 endUpdate가 모든 행의 높이를
    // 다시 더한다(픽셀 스크롤 길이). 행이 늘 때마다 이 함수가 불리므로 평면 보기 100만 행에서는 매번 수백 ms였다.
    if (view_->options().cellHeight() != recordGeometry_.cellHeight()) view_->options().setCellHeight(recordGeometry_.cellHeight());
    // Qtitan insets the group caption by PM_HeaderMargin on every side. The row must hold the group
    // font plus both insets, or a large list font clips the caption's lower part.
    const int GroupText = QFontMetrics(view_->options().groupRowFont(0)).height();
    const int GroupMargin = grid_->style()->pixelMetric(QStyle::PM_HeaderMargin, nullptr, grid_);
    view_->options().setGroupRowHeight(qMax(GroupText + 12, GroupText + 2 * GroupMargin + 2));
    auto GroupPalette = grid_->palette();
    GroupPalette.setColor(QPalette::All, QPalette::Base, recordColors_[fm::style::Token::Head]);
    GroupPalette.setColor(QPalette::All, QPalette::Window, recordColors_[fm::style::Token::Head]);
    GroupPalette.setColor(QPalette::All, QPalette::BrightText, recordColors_[fm::style::Token::Fg]);
    GroupPalette.setColor(QPalette::All, QPalette::Text, recordColors_[fm::style::Token::Fg]);
    GroupPalette.setColor(QPalette::All, QPalette::Dark, recordColors_[fm::style::Token::Head]);
    GroupPalette.setColor(QPalette::All, QPalette::Highlight, recordColors_[fm::style::Token::InvCur]);
    GroupPalette.setColor(QPalette::All, QPalette::HighlightedText, recordColors_[fm::style::Token::OnInvCur]);
    view_->options().setGroupPalette(0, GroupPalette);
    applyColumnHeight();
    view_->endUpdate();
    columnAdapter_->ApplyPending();
    if (Changed) columnAdapter_->RestoreViewport(Anchor);
    grid_->viewport()->update();
    if (Changed) emit sigListPresentationChanged();
}

void CGridView::applyColumnHeight()
{
    // 종이색 1줄 목록의 열 머리글은 40(Carbon 시안 9a: 목록 글꼴 D2Coding 21px 머리글 = md 높이). 2줄은 머리글이
    // 두 줄이라 레코드 치수의 절반을 그대로 쓴다. 큰 목록 글꼴이면 글꼴 높이 + 4 가 이긴다.
    const int HeaderFloor = recordGeometry_.twoLine ? recordGeometry_.headerHeight / 2
        : recordGeometry_.paper ? PaperListHeaderHeight : recordGeometry_.headerHeight;
    const int Height = std::max(QFontMetrics(view_->options().columnFont()).height() + 4, HeaderFloor);
    if (view_->options().columnHeight() != Height) view_->options().setColumnHeight(Height);
}

void CGridView::captureListingReset(bool ChangingColumns)
{
    resetRenameClicks(); groupingReset_ = true;
    resetSelection_ = CaptureSelection(); resetFocus_ = CaptureFocus();
    resetFocusFallback_.clear();
    resetPath_ = model_->property("hc.snapshotLocation").toString();
    const auto* Native = qobject_cast<const CFSModel*>(model_);
    const bool SameLocation = !Native || resetPath_ == hc::workspace::LocationKey(Native->WorkspaceLocation());
    // Only a refresh of the same listing can restore a neighboring entry.
    if (!ChangingColumns && SameLocation && !resetFocus_.isEmpty() && !resetFocus_.startsWith("@group:")) {
        const bool Indexed = Native && Native->HasIncomingSelectionIndex() && (!proxy_ || qobject_cast<CFSProxyModel*>(proxy_));
        const auto Remember = [this, Native, Indexed](int At) {
            const auto Row = view_->getRow(At);
            if (Row.type() != Qtitan::GridRow::DataRow) return false;
            const auto Key = sourceSelectionKey(Row.modelIndex(0));
            if (Key.isEmpty() || (Indexed && !Native->IncomingHasSelectionKey(Key))) return false;
            resetFocusFallback_.append(Key);
            return Indexed;
        };
        if (!Indexed || !Native->IncomingHasSelectionKey(resetFocus_)) {
            const int FocusRow = view_->focusedRowIndex();
            for (int At = FocusRow + 1; At < view_->getRowCount(); ++At) if (Remember(At)) break;
            if (!Indexed || resetFocusFallback_.isEmpty())
                for (int At = FocusRow - 1; At >= 0; --At) if (Remember(At)) break;
        }
    }
    if (!resetPath_.isEmpty()) navigationScroll_.insert(resetPath_, new QJsonObject(CaptureScrollState()));
    model_->setProperty("hc.selectAllEntries", false);
    QScopedValueRollback GroupGuard(groupingProjection_, true); view_->deselectAll();
}

void CGridView::SetModel( CFsModelT* Source, QAbstractProxyModel* Proxy, ColumnView* Columns )
{
    pendingNavigationKey_ = 0;
    pendingSelectionKeys_.clear(); selectionHeldKey_ = 0;
    if (auto* Native = qobject_cast<CFSModel*>(model_)) Native->SetSelectionInputActive(false);
    CancelRename();
    if (auto* Old = qobject_cast<CFSModel*>(model_); Old && Old != Source) Old->SetIconViewport({}, false);
    if (Source && !Source->QObject::parent()) Source->setParent(this);
    if (Proxy && !Proxy->QObject::parent()) Proxy->setParent(this);
    if( view_ == nullptr )
        return;

    if( Source == nullptr || Columns == nullptr )
        return;

    // Qtitan's progress estimate evaluates log(0) when sorting an empty model.
    // Cancel only that vacuous sort through its public hook; retain the sort rule
    // so later asynchronous rows are sorted normally, including empty directories.
    const auto Controller = view_->modelController();
    if (!Controller->property("hc.emptySortGuard").toBool())
    {
        connect(Controller, &Qtitan::GridModelController::aboutToBeSorted, this, [Controller](bool& Cancel) {
            if (Controller->getRecordCount() == 0) Cancel = true;
        }, Qt::DirectConnection);
        Controller->setProperty("hc.emptySortGuard", true);
    }

    appliedDisplaySettings_ = {};
    if (model_ != Source) navigationScroll_.clear();
    if(hc::startup::Enabled() && model_ != Source){
        connect(Source,&QAbstractItemModel::modelAboutToBeReset,this,[this]{startupPaints_.clear();});
        connect(Source,&QAbstractItemModel::dataChanged,this,[this](const QModelIndex& A,const QModelIndex& B,const QList<int>& Roles){
            if(Roles.isEmpty()||Roles.contains(Qt::ForegroundRole)||Roles.contains(Qt::BackgroundRole)||Roles.contains(Qt::FontRole)||Roles.contains(CFSModel::FileEffectsRole)||Roles.contains(CFSModel::FileColorOverrideRole)||Roles.contains(CFSModel::ClipboardCutRole))
                for(int Row=A.row();Row<=B.row();++Row)startupPaints_.remove(Row);
        });
        startupTraceTimer_.setInterval(16);connect(&startupTraceTimer_,&QTimer::timeout,this,&CGridView::StartupPaintCompleted,Qt::UniqueConnection);startupTraceTimer_.start();
    }
    model_ = Source;
    proxy_ = Proxy;
    for (const auto& Connection : nameSampleConnections_) disconnect(Connection);
    nameSamplesValid_ = false;
    auto* DisplayModel = Proxy ? static_cast<QAbstractItemModel*>(Proxy) : Source;
    const auto Invalidate = [this] { if (std::exchange(nameSamplesValid_, false)) requestPresentation(); };
    nameSampleConnections_ = {
        connect(DisplayModel, &QAbstractItemModel::modelReset, this, Invalidate),
        connect(DisplayModel, &QAbstractItemModel::layoutChanged, this, Invalidate),
        connect(DisplayModel, &QAbstractItemModel::rowsInserted, this, Invalidate),
        connect(DisplayModel, &QAbstractItemModel::rowsRemoved, this, Invalidate),
        connect(DisplayModel, &QAbstractItemModel::rowsMoved, this, Invalidate),
        connect(DisplayModel, &QAbstractItemModel::dataChanged, this,
            [Invalidate](const QModelIndex& First, const QModelIndex&, const QList<int>& Roles) {
                if (First.column() == 0 && (Roles.isEmpty() || Roles.contains(Qt::DisplayRole) || Roles.contains(Qt::EditRole))) Invalidate();
            })
    };
    Controller->setPartialDataUpdatesEnabled(qobject_cast<CFSModel*>(Source) != nullptr);
    if (thumbnailModel_) thumbnailModel_->Bind(Proxy ? static_cast<QAbstractItemModel*>(Proxy) : Source);
    // HC-QTN-005: 8.2.0 can retain selection ranges across a model reset.
    // Clear them before rows disappear: selectedRowIndexes otherwise dereferences
    // an invalid GridRow, and old row positions must not target different files.
    disconnect(selectionReset_);
    selectionReset_ = connect(Source, &QAbstractItemModel::modelAboutToBeReset,
        this, [this] {
            // A watcher can publish another listing after we have opened the adjacent editor.
            // Keep the live editor until the grid has restored its cursor and sorted its rows.
            if (renameEditor_ && !renameSubmitting_ && !renameAwaitingRefresh_ && renameResetKey_.isEmpty()) {
                renameResetKey_ = sourceSelectionKey(renameIndex_);
                if (!renameResetKey_.isEmpty())
                    QTimer::singleShot(0, this, &CGridView::restoreRenameAfterReset);
            }
            automaticScroll_ = {};
            if (!publishingDirectoryColumns_) captureListingReset();
        }, Qt::DirectConnection);
    disconnect(automaticInsertScroll_); disconnect(automaticRemoveScroll_);
    automaticScroll_ = {};
    const auto CaptureAutomaticScroll = [this, Source] {
        const auto* Native = qobject_cast<const CFSModel*>(Source);
        if (Native && Native->IsAutomaticRefresh() && Native->UsesIndexedOrder() && isVisible())
            automaticScroll_ = CaptureScrollState();
    };
    automaticInsertScroll_ = connect(Source, &QAbstractItemModel::rowsAboutToBeInserted, this, CaptureAutomaticScroll);
    automaticRemoveScroll_ = connect(Source, &QAbstractItemModel::rowsAboutToBeRemoved, this, CaptureAutomaticScroll);
    disconnect(selectionRestore_);
    selectionRestore_ = connect(Source, &CFsModelT::sigRefreshCompleted, this, [this] {
        if (pendingNavigationKey_) QTimer::singleShot(0, this, &CGridView::applyNavigationKey);
        if (!automaticScroll_.isEmpty()) RestoreScrollState(std::exchange(automaticScroll_, {}));
        const auto Path = model_->property("hc.snapshotLocation").toString();
        const bool ChangedDirectory = !resetPath_.isEmpty() && resetPath_ != Path;
        // Native reset initially targets row zero, which can be a group header.
        // Finish grouping before resolving any new-directory or parent cursor.
        if (ChangedDirectory && groupingTimer_.isActive() && !groupingProjection_ && !groupingUpdateDepth_) applyGrouping();
        const auto* SavedScroll = !resetPath_.isEmpty() && resetPath_ != Path ? navigationScroll_.object(Path) : nullptr;
        const auto ReturnScroll = SavedScroll ? *SavedScroll : QJsonObject{};
        bool ParentFocused = false;
        // Focusing the parent entry can scroll it to the viewport edge. Apply
        // the saved anchor afterwards so returning preserves its screen position.
        const auto RestoreScroll = qScopeGuard([this, ReturnScroll, &ParentFocused] { if (ParentFocused) RestoreScrollState(ReturnScroll); });
        if (!resetPath_.isEmpty() && resetPath_ == model_->property("hc.snapshotLocation").toString()) {
            auto Focus = resetFocus_;
            const auto* Native = qobject_cast<const CFSModel*>(model_);
            const bool Indexed = Native && Native->HasSelectionRowLookup();
            const auto FindVisible = [this, Native](const QString& Key) {
                const auto Source = Native->IndexForSelectionKey(Key);
                return proxy_ ? proxy_->mapFromSource(Source) : Source;
            };
            if (!Focus.isEmpty() && !Focus.startsWith("@group:")) {
                if (Indexed) {
                    if (!FindVisible(Focus).isValid()) {
                        Focus.clear();
                        for (const auto& Key : resetFocusFallback_) if (FindVisible(Key).isValid()) { Focus = Key; break; }
                    }
                } else {
                    QSet<QString> Present;
                    for (const auto& Index : SelectionCandidates()) Present.insert(sourceSelectionKey(Index));
                    if (!Present.contains(Focus)) {
                        Focus.clear();
                        for (const auto& Key : resetFocusFallback_) if (Present.contains(Key)) { Focus = Key; break; }
                    }
                }
            }
            RestoreSelection(resetSelection_, Focus);
            // A refresh restores a saved entry after the new native grouping
            // settles. Explicit group-collapse commands retain their header.
            if (!Focus.isEmpty() && !Focus.startsWith("@group:")) {
                QModelIndex Visible;
                if (Indexed) Visible = FindVisible(Focus);
                else for (const auto& Source : SelectionCandidates()) {
                    if (sourceSelectionKey(Source) == Focus) { Visible = proxy_ ? proxy_->mapFromSource(Source) : Source; break; }
                }
                if (Visible.isValid()) {
                    QScopedValueRollback Guard(groupingProjection_, true);
                    const auto Position = view_->modelController()->ensureVisible(Visible);
                    if (Position >= 0) view_->setFocusedRowIndex(Position, Qt::ControlModifier);
                }
            }
            if (!Focus.isEmpty() && Focus != resetFocus_) {
                const auto Row = view_->focusedRow();
                bool Visible = false;
                for (const auto& Hit : grid_->hitInfoAll())
                    if (Hit.info() == Qtitan::GridHitInfo::Cell && Hit.row().rowIndex() == Row.rowIndex()
                        && Hit.rect().top() >= 0 && Hit.rect().bottom() < grid_->viewport()->height()) { Visible = true; break; }
                if (Row.isValid() && !Visible) view_->scrollToIndex(Row.modelIndex(0), false);
            }
        }
        // A model reset moves the cursor to the first row, but Qtitan keeps
        // the old pixel scroll offset. Only a different published location
        // starts at the top; refreshes retain their viewport and parent
        // navigation restores its saved anchor below.
        const auto NativeModel = qobject_cast<CFSModel*>(model_);
        if (!resetPath_.isEmpty() && !Path.isEmpty() && Path != resetPath_ && (!NativeModel || !NativeModel->LastNavigationError())) {
            view_->verticalScrollBar()->setValue(0);
        }
        resetPath_.clear(); resetSelection_.clear(); resetFocus_.clear(); resetFocusFallback_.clear();
        const auto Previous = model_->property("hc.parentFocusName").toString();
        const auto PreviousRoot = model_->property("hc.parentFocusPath").toString();
        const bool ParentNavigation = model_->property("hc.parentNavigation").toBool();
        model_->setProperty("hc.parentFocusPath", QVariant{});
        model_->setProperty("hc.parentFocusName", QVariant{}); model_->setProperty("hc.parentNavigation", false);
        const auto Native = qobject_cast<CFSModel*>(model_);
        if (Native && Native->LastNavigationError()) return;
        if (!ParentNavigation) {
            // Entering a location starts on '..' (pinned above group headers);
            // locations without one start on their first visible entry.
            if (ChangedDirectory) focusFirstEntry();
            return;
        }
        focusFirstEntry();
        if (!hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["focusPreviousDirectory"].toBool(hc::defaults::DefaultValue("general/focusPreviousDirectory").toBool())) return;
        int Start = 0;
        if (PreviousRoot.isEmpty() && !Previous.isEmpty() && Native && Native->HasSelectionRowLookup()) {
            auto Location = Native->WorkspaceLocation();
            if (Location.kind_ == hc::storage::LocatorKind::Local || Location.kind_ == hc::storage::LocatorKind::Smb) {
                hc::storage::EntrySnapshot Child;
                Child.locator_ = Location;
                Child.locator_.root_ = QDir::toNativeSeparators(QDir(QString::fromStdString(Location.root_)).filePath(Previous)).toStdString();
                const auto Found = Native->IndexForSelectionKey(hc::workspace::SelectionKey(Child));
                if (Found.isValid() && model_->GetName(Found) == Previous) Start = Found.row();
            }
        }
        for (int Index = Start; (!Previous.isEmpty() || !PreviousRoot.isEmpty()) && Index < model_->rowCount(); ++Index) {
            const auto Source = model_->index(Index, 0);
            if (!PreviousRoot.isEmpty()) {
                // Shell drive labels are localized; match their filesystem identity.
                const auto Item = model_->GetFileInfo(Source);
                QString Path = model_->GetName(Source);
                if (const auto* Own = Item && Item->storageEntry_ ? hc::storage::FilesystemPath(*Item->storageEntry_) : nullptr)
                    Path = QString::fromStdString(*Own);
                if (QDir::cleanPath(QDir::fromNativeSeparators(Path)).compare(
                    QDir::cleanPath(QDir::fromNativeSeparators(PreviousRoot)), Qt::CaseInsensitive) != 0) continue;
            } else if (model_->GetName(Source) != Previous) continue;
            const auto Visible = proxy_ ? proxy_->mapFromSource(Source) : Source;
            if (!Visible.isValid()) break;
            const auto Position = view_->modelController()->ensureVisible(Visible);
            const auto Row = view_->getRow(Position);
            if (Row.isValid() && Row.type() == Qtitan::GridRow::DataRow) {
                RestoreSelection(CaptureSelection(), sourceSelectionKey(Source)); ParentFocused = true;
            }
            break;
        }
    });
    if (auto* Native = qobject_cast<CFSModel*>(model_); Native && !Native->property("hc.columnSignals").toBool()) {
        Native->setProperty("hc.columnSignals", true);
        connectAutomaticColumns(Native);
        connect(Native, &CFSModel::ColumnDisplayChanging, this, [this] { view_->beginUpdate(); });
        connect(Native, &CFSModel::ColumnDisplayChanged, this, [this] { view_->endUpdate(); });
        connect(Native, &CFSModel::ColumnValuesChanging, this, [this, Native] {
            if (groupingUpdateDepth_++ == 0) {
                if (!groupingProjection_) {
                    querySelection_ = CaptureSelection(); queryFocus_ = CaptureFocus(); queryScroll_ = CaptureScrollState();
                    const int Row = view_->focusedRowIndex();
                    if (Native->HasQuerySort() && Row >= 0 && Row < view_->getRowCount() && !queryFocus_.isEmpty()) {
                        auto* Layout = static_cast<Qtitan::GridViewBase*>(view_)->layout();
                        const int Offset = queryScroll_["y"].toInt() - Layout->getRowScrollPos(Row);
                        if (Offset <= 0 && Offset > -grid_->viewport()->height()) {
                            queryScroll_["kind"] = "focus";
                            queryScroll_["anchor"] = queryFocus_;
                            queryScroll_["offset"] = Offset;
                        }
                    }
                }
                view_->beginUpdate();
            }
        });
        connect(Native, &CFSModel::ColumnValuesChanged, this, [this] {
            if (groupingUpdateDepth_ > 0 && --groupingUpdateDepth_ == 0) {
                const bool Restore = !groupingProjection_;
                QScopedValueRollback GroupGuard(groupingProjection_, true); view_->endUpdate();
                if (Restore) { applyGroupExpansion(); RestoreSelection(querySelection_, queryFocus_); RestoreScrollState(queryScroll_); }
            }
        });
        connect(Native, &CFSModel::ColumnQueryStatus, this, [this, Native](const QString& Text) {
            const bool Partial = Native->NetworkSortPartial();
            if (!Partial) { networkStatusHide_.stop(); networkStatusFolded_ = false; }
            columnStatusText_ = Text;
            if (Partial && networkStatusFolded_) return;
            if (auto* Stop = findChild<QPushButton*>("hc.columns.stop")) {
                Stop->setVisible(!Partial && !Native->SortStopped());
                Stop->setText(Native->SortCollecting() ? tr("중지") : tr("컬럼 조회 중지"));
            }
            if (auto* Resume = findChild<QPushButton*>("hc.columns.resume")) Resume->setVisible(!Partial && !Native->SortCollecting());
            // Checks that finish within a moment never flash the overlay on folder entry;
            // a visible overlay follows the text at once and hides as soon as nothing is left.
            if (Text.isEmpty()) { columnStatusDelay_.stop(); columnStatus_->parentWidget()->setVisible(false); return; }
            if (columnStatus_->parentWidget()->isVisible()) showColumnStatus();
            else if (!columnStatusDelay_.isActive()) columnStatusDelay_.start();
        });
        connect(Native, &CFSModel::ColumnSortCancelled, this, [this, Native] {
            QScopedValueRollback Publishing(publishingDirectoryColumns_, true);
            view_->beginUpdate();
            for (int Index = 0; Index < model_->columnCount(); ++Index) {
                auto* GridColumn = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index));
                if (GridColumn) GridColumn->setSortOrder(Qtitan::SortNone);
            }
            for (const auto& Sort : Native->ColumnSorts()) for (int Index = 0; Index < model_->columnCount(); ++Index)
                if (QUuid(columnAdapter_->ColumnId(Index)) == Sort.columnId_) {
                    auto* GridColumn = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index));
                    if (GridColumn) GridColumn->setSortOrder(Sort.order_ == Qt::AscendingOrder ? Qtitan::SortAscending : Qtitan::SortDescending);
                }
            view_->endUpdate();
            columnSortTimer_.stop();
        });
    }
    model_->SetColumnView( *Columns );
    if (!Source->property("hc.presentationSignals").toBool()) {
        Source->setProperty("hc.presentationSignals", true);
        const auto Schedule = [this] { requestPresentation(); };
        connect(Source, &QAbstractItemModel::layoutChanged, this, [this] { startupPaints_.clear(); requestIconViewport(); });
        connect(Source, &QAbstractItemModel::modelReset, this, Schedule);
        connect(Source, &QAbstractItemModel::modelReset, this, [this] { groupingTimer_.start(0); });
        connect(Source, &QAbstractItemModel::rowsInserted, this, Schedule);
        connect(Source, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex& First, const QModelIndex& Last, const QList<int>& Roles) {
            // Auto one/two-line layout samples names (column 0). A zone/metadata
            // completion does not change that geometry or the directory policy.
            if (First.column() <= 0 && Last.column() >= 0
                && (Roles.isEmpty() || Roles.contains(Qt::DisplayRole) || Roles.contains(Qt::EditRole))) requestPresentation();
        });
        if (Proxy) {
            connect(Proxy, &QAbstractItemModel::modelReset, this, Schedule);
            connect(Proxy, &QAbstractItemModel::layoutChanged, this, Schedule);
            connect(Proxy, &QAbstractItemModel::rowsInserted, this, Schedule);
        }
    }

    // Only this file grid publishes a total, signed rank on each sortable column.
    if (qobject_cast<CFSModel*>(Source)) {
        auto* GridModel = Proxy ? static_cast<QAbstractItemModel*>(Proxy) : Source;
        GridModel->setProperty("hc.gridRankRole", CFSModel::GridSortRole);
    }
    if( Proxy != nullptr )
    {
        proxy_->setSourceModel( model_ );
        view_->setModel( proxy_ );
    }
    else
    {
        view_->setModel( model_ );
    }

    bindGridColumns(*Columns);
    groupingTimer_.start(0);
    if (auto* Native = qobject_cast<CFSModel*>(model_)) Native->SetColumnSorts(Columns->profile_.sorts_);
    ApplyDisplaySettings();
}

void CGridView::bindGridColumns(const ColumnView& Columns)
{
    QScopedValueRollback Publishing(publishingDirectoryColumns_, true);
    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    const auto SortCase = General["sortCaseSensitive"].toBool(hc::defaults::DefaultValue("general/sortCaseSensitive").toBool());
    const auto SortLocale = General["sortLocaleAware"].toBool(hc::defaults::DefaultValue("general/sortLocaleAware").toBool());
    const auto SortNumeric = General["sortNumericAware"].toBool(hc::defaults::DefaultValue("general/sortNumericAware").toBool());
    view_->beginUpdate();
    Qtitan::GridBandedTableColumn* GridColumn = nullptr;
    
    for( const auto& Column : Columns.VecColumns )
    {
        GridColumn = view_->addColumn( Column.Index, Column.definition_.title_ );
        if( GridColumn != nullptr )
        {
            GridColumn->setBandIndex( 0 );
            GridColumn->setAutoWidth( true );
            GridColumn->setRowIndex( 0 );
            GridColumn->setMinWidth( 30 );
            // GridColumn->setWidth( 100 );
              GridColumn->setProperty("hc.columnId", Column.definition_.id_);
              GridColumn->setProperty("hc.everything.path", Column.definition_.fieldId_ == "file.parentPath");
            GridColumn->dataBinding()->setSortRole(static_cast<Qt::ItemDataRole>(CFSModel::GridSortRole));
            GridColumn->setSortCaseSensitivity(SortCase);
            GridColumn->setSortLocaleAware(SortLocale);
            GridColumn->setFilterButtonVisible( false );
            GridColumn->setEditorType(Qtitan::GridEditor::DelegateAdapter);
            auto* Repository = static_cast<Qtitan::GridDelegateAdapterEditorRepository*>(GridColumn->editorRepository());
            Repository->setDelegate(new ProductCellDelegate(this, Repository));
            Repository->setReuseCellPaintOption(true);
            // setEditorType replaces the repository and restores its default triggers.
            // File renames use the product editor; model cells are display-only.
            GridColumn->editorRepository()->setEditorActivationPolicy(GridEditor::ActivationPolicy());
            GridColumn->editorRepository()->setEditable(false);
            // 머리글은 가운데, 셀은 열 정의의 정렬. 저장소를 바꾼 setEditorType 뒤에 건다.
            hc::ui::SetColumnAlignment(GridColumn, Column.definition_.alignment_);
        }
    }

    // Percentage/fixed widths are applied by QtitanColumnAdapter after header measurement.
    view_->bestFit( FitToHeader );
    for (int Position = 0; Position < Columns.profile_.columns_.size(); ++Position)
        for (const auto& Column : Columns.VecColumns)
            if (Column.definition_.id_ == Columns.profile_.columns_[Position].id_)
                view_->getColumnByModelColumn(Column.Index)->setVisualIndex(Position);
    for (const auto& Sort : Columns.profile_.sorts_) {
        for (const auto& Column : Columns.VecColumns)
            if (Column.definition_.id_ == Sort.columnId_)
                static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Column.Index))->setSortOrder(
                    Sort.order_ == Qt::AscendingOrder ? Qtitan::SortAscending : Qtitan::SortDescending, SortNumeric);
    }
    wideBase_ = Columns.base_;
    columnAdapter_->Bind(Columns);
    view_->endUpdate();
    requestPresentation();
}

void CGridView::ApplyDisplaySettings()
{
    if (!model_ || !view_) return;
    const auto General = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject();
    // A theme-only notification must not refresh/sort the entire controller:
    // doing so can close an editor and move the viewport.
    requestPresentation();
    auto Display = General; Display.remove("filePanel");
    if (Display == appliedDisplaySettings_) return;
    appliedDisplaySettings_ = Display;
    const auto Selection = CaptureSelection(); const auto Focus = CaptureFocus();
    view_->beginUpdate();
    if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->ApplyDisplaySettings();
    for (int Index = 0; Index < model_->columnCount(); ++Index) {
        auto* Column = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index)); if (!Column) continue;
        Column->setSortCaseSensitivity(General["sortCaseSensitive"].toBool(hc::defaults::DefaultValue("general/sortCaseSensitive").toBool()));
        Column->setSortLocaleAware(General["sortLocaleAware"].toBool(hc::defaults::DefaultValue("general/sortLocaleAware").toBool()));
        const auto Order = Column->sortOrder();
        Column->setSortOrder(Order, General["sortNumericAware"].toBool(hc::defaults::DefaultValue("general/sortNumericAware").toBool()));
    }
    view_->modelController()->refresh();
    view_->endUpdate();
    RestoreSelection(Selection, Focus);
}

void CGridView::ApplyColorScheme( const TyColorScheme& ColorScheme )
{
    startupPaints_.clear();
    if( view_ == nullptr )
        return;

    // Qtitan reloads the active editor even for appearance-only dataChanged.
    // Only the file-name column is editable here; retain its draft and caret.
    QPointer<Qtitan::GridEditor> Editor = view_->activeEditor();
    QPointer<QLineEdit> Input = Editor ? qobject_cast<QLineEdit*>(Editor->getCellWidget()) : nullptr;
    const auto Draft = Input ? Input->text() : QString{};
    const int Cursor = Input ? Input->cursorPosition() : 0;
    const int SelectionStart = Input ? Input->selectionStart() : -1;
    const int SelectionLength = Input ? Input->selectedText().size() : 0;
    const bool Modified = Editor && Editor->isContextModified();
    const auto RestoreEditor = qScopeGuard([&] {
        if (!Input || !Editor || view_->activeEditor() != Editor) return;
        Input->setText(Draft);
        if (Modified) emit Input->textEdited(Draft);
        Input->setCursorPosition(Cursor);
        if (SelectionStart >= 0) {
            const bool Backward = Cursor == SelectionStart;
            Input->setSelection(Backward ? SelectionStart + SelectionLength : SelectionStart,
                Backward ? -SelectionLength : SelectionLength);
        }
    });

    if( model_ != nullptr )
        model_->SetColorScheme( ColorScheme );

    ApplyDisplaySettings();
    // RowFocus 색상 등 적용
    view_->beginUpdate();
    auto& BaseOpts = view_->options();
    grid_->setFont(ColorScheme.FileList_Font);
#ifdef HC_INSPECTOR_ENABLED
    grid_->setProperty("hc.inspector.fontRole",QStringLiteral("목록 · appearance/fonts/list"));
#endif
    otherColumnPx_ = ColorScheme.otherColumnPx_;
    otherColumnFamily_ = ColorScheme.otherColumnFamily_;
    thumbnailFont_ = ColorScheme.captionFont_;
    captionBase_ = ColorScheme.captionBase_;
    if (thumbnails_) { thumbnails_->setFont(thumbnailFont_); thumbnails_->listView()->setPalette(QApplication::palette()); }
    recordColors_ = fm::style::themeColorsFor(this);
    recordColors_.setColor(fm::style::Token::Surface, ColorScheme.FileList_BGColor);
    recordColors_.setColor(fm::style::Token::Fg, ColorScheme.FileList_FGColor);
    listAppearance_.invertCursor = ColorScheme.IsInverseCursor;
    listAppearance_.invertSelection = ColorScheme.IsInverseSelect;
    BaseOpts.setTransparentBackground(false);
    view_->fileManagerOptions().setInvertedCursor(ColorScheme.IsInverseCursor);
    BaseOpts.setSelectedInverseColor(ColorScheme.IsInverseSelect);
    // Qtitan pins the viewport palette and caches header primitives. A theme
    // change must refresh both even when the QApplication style is unchanged.
    grid_->setPalette(QApplication::palette());
    grid_->viewport()->setPalette(QApplication::palette());
    QEvent StyleChange(QEvent::StyleChange);
    QApplication::sendEvent(grid_, &StyleChange);
    for (int Index = 0; model_ && Index < model_->columnCount(); ++Index)
        if (auto* Column = view_->getColumnByModelColumn(Index)) {
            Column->setTextColor(ColorScheme.FileList_FGColor);
            Column->setBackgroundColor(Qt::transparent);
        }

    if( ColorScheme.FileList_BGColor.isValid() == true )
        BaseOpts.setBackgroundColor( ColorScheme.FileList_BGColor );

    syncViewportBackground();

    BaseOpts.setSelectedBackgroundColor(recordColors_[fm::style::Token::SelIn]);
    BaseOpts.setRowFocusColor(recordColors_[fm::style::Token::InvCur]);
    // 선택색과 커서색을 지정하면 Qtitan이 모든 옵션의 글꼴을 목록 값으로 초기화한다.
    BaseOpts.setColumnFont(ColorScheme.headerFont_);
    BaseOpts.setGroupRowFont(ColorScheme.headerFont_);

    view_->endUpdate();
    requestPresentation();
}

void CGridView::SetPanelActive(bool Active)
{
    if (!Active) { pendingNavigationKey_ = 0; resetRenameClicks(); finishSelectionInput(); }
    if (panelActive_ != Active) startupPaints_.clear();
    panelActive_ = Active;
    if (thumbnails_) thumbnails_->setPaneActive(Active);
    grid_->viewport()->update(); requestIconViewport();
    // Keep the logical cursor and marks intact; only suppress cursor painting.
    if (view_ && view_->options().showFocusDecoration() != Active)
        view_->options().setShowFocusDecoration(Active);
}

bool CGridView::IsEditing() const
{
    if (renameEditor_ || renameAwaitingRefresh_) return true;
    if( view_ == nullptr )
        return false;

    return view_->activeEditor() != nullptr;
}

bool CGridView::BeginRename(const QModelIndex& Index, bool SelectExtension, RenameHandler Handler)
{
    resetRenameClicks();
    if (renameEditor_) {
        if (!renameSubmitting_ && !renameAwaitingRefresh_)
            selectRenameText(renameEditor_->selectedText() != renameEditor_->text());
        return true;
    }
    auto* Native = qobject_cast<CFSModel*>(model_);
    if (!Native || !Native->CanUseSnapshot() || !Native->ProviderEnabled() || IsThumbnailMode()) return false;
    auto Source = Index.isValid() ? Index : retrieveCursorIndex();
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (!Source.isValid() || Source.model() != model_) return false;
    const auto Item = model_->GetFileInfo(Source);
    if (!Item || Item->Name_ == "..") return false;
    if (view_->activeEditor()) view_->hideEditor();
    renameIndex_ = Source.siblingAtColumn(0);
    renameOriginal_ = Item->Name_; renameLocation_ = model_->GetCurrentPathWithRoot();
    renameHandler_ = std::move(Handler); renameSelectExtension_ = SelectExtension;
    renameSubmitting_ = renameAwaitingRefresh_ = renameRetry_ = false; renameDirection_ = 0;
    ++renameGeneration_;
    if (!focusRenameRow()) { CancelRename(); return false; }
    renameEditor_ = new QLineEdit(renameOriginal_, grid_->viewport());
    renameEditor_->setObjectName("hc.file.renameEditor");
    renameEditor_->setAccessibleName(tr("파일 이름 변경"));
    renameEditor_->setToolTip(tr("이름 변경 단축키: 선택 전환 · 위/아래: 완료 후 이전/다음 항목 · Esc: 취소"));
    renameEditor_->setFont(grid_->font());
    renameEditor_->setFrame(false);
    // Cancel QLineEdit's 2 px text inset so the name starts where the cell painted it.
    renameEditor_->setTextMargins(-2, 0, 0, 0);
    // 바탕 · 테두리 · 아이콘은 아래 입력 틀이 그린다. 편집기는 글자와 선택만 그린다.
    auto EditorPalette = renameEditor_->palette();
    EditorPalette.setColor(QPalette::All, QPalette::Base, Qt::transparent);
    renameEditor_->setPalette(EditorPalette);
    renameFrame_ = new RenameFrame(renameEditor_, grid_->viewport());
    renameFrame_->stackUnder(renameEditor_);
    renameEditor_->installEventFilter(this);
    positionRenameEditor();
    if (!renameEditor_) return false;
    renameFrame_->show(); renameFrame_->stackUnder(renameEditor_);
    renameEditor_->show(); renameEditor_->raise(); renameEditor_->setFocus(Qt::ShortcutFocusReason);
    selectRenameText(SelectExtension); renameTimer_.start();
    return true;
}

void CGridView::CancelRename()
{
    clearRenameEditor();
    if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->EndInlineRenameOrder();
}

void CGridView::clearRenameEditor()
{
    resetRenameClicks();
    ++renameGeneration_;
    renameTimer_.stop();
    if (renameEditor_) {
        renameEditor_->removeEventFilter(this); renameEditor_->hide(); renameEditor_->deleteLater(); renameEditor_ = nullptr;
    }
    if (renameFrame_) { renameFrame_->hide(); renameFrame_->deleteLater(); renameFrame_ = nullptr; }
    renameIndex_ = renameNextIndex_ = QPersistentModelIndex{};
    renameHomePending_ = false; renameHandler_ = {}; renameResetKey_.clear(); renameDraft_.clear();
    renameSubmitting_ = renameAwaitingRefresh_ = renameRetry_ = false;
}

void CGridView::selectRenameText(bool IncludeExtension)
{
    if (renameEditor_) hc::ui::SelectRenameText(renameEditor_, IncludeExtension);
}

bool CGridView::focusRenameRow()
{
    const auto Visible = proxy_ ? proxy_->mapFromSource(renameIndex_) : QModelIndex(renameIndex_);
    if (!Visible.isValid()) return false;
    const auto Row = view_->getRow(Visible);
    if (!Row.isValid()) return false;
    if (view_->focusedRowIndex() != Row.rowIndex()) view_->setFocusedRowIndex(Row.rowIndex());
    // Hit rectangles use viewport coordinates, whereas the rows mask is local to the rows panel.
    // Only scroll to a clipped name, since scrollToIndex(false) bottom-aligns the row.
    auto* RowsPanel = BaseView()->layout()->rowsPanel();
    const auto Mask = RowsPanel->mask().rect();
    const QRect RowsRect(RowsPanel->mapToSite(Mask.topLeft()), Mask.size());
    bool NameVisible = false;
    for (const auto& Hit : grid_->hitInfoAll()) {
        if (Hit.info() == Qtitan::GridHitInfo::Cell && Hit.row().rowIndex() == Row.rowIndex() && Hit.modelIndex().column() == 0
            && Hit.rect().top() >= RowsRect.top() && Hit.rect().bottom() <= RowsRect.bottom()) { NameVisible = true; break; }
    }
    if (!NameVisible) view_->scrollToIndex(Visible, false);
    return true;
}

void CGridView::restoreRenameAfterReset()
{
    if (renameResetKey_.isEmpty()) return;
    if (model_->GetCurrentPathWithRoot() != renameLocation_) { CancelRename(); return; }
    const auto* Native = qobject_cast<const CFSModel*>(model_);
    QModelIndex Source;
    if (Native && Native->HasSelectionRowLookup()) Source = Native->IndexForSelectionKey(renameResetKey_);
    else for (int Row = 0; Row < model_->rowCount(); ++Row) {
        const auto Index = model_->index(Row, 0);
        if (sourceSelectionKey(Index) == renameResetKey_) { Source = Index; break; }
    }
    renameIndex_ = Source;
    if (!focusRenameRow()) { CancelRename(); return; }
    renameResetKey_.clear();
    positionRenameEditor();
}

void CGridView::positionRenameEditor()
{
    if (!renameEditor_ || renameSubmitting_ || renameAwaitingRefresh_ || !renameResetKey_.isEmpty()) return;
    if (!renameIndex_.isValid() || model_->GetCurrentPathWithRoot() != renameLocation_) { CancelRename(); return; }
    const auto Visible = proxy_ ? proxy_->mapFromSource(renameIndex_) : QModelIndex(renameIndex_);
    const auto Row = view_->getRow(Visible);
    for (const auto& Hit : grid_->hitInfoAll()) {
        if (Hit.info() != Qtitan::GridHitInfo::Cell || Hit.row().rowIndex() != Row.rowIndex() || Hit.modelIndex().column() != 0) continue;
        auto NameCell = Hit.rect();
        if (FlatTreeVisible()) NameCell.setLeft(NameCell.left() + (renameIndex_.data(CFSModel::FlatTreeDepthRole).toInt() + 1) * FlatTreeStep);
        const auto Icon = Visible.data(Qt::DecorationRole);
        const bool HasIcon = ProductHasIcon(Icon);
        auto Rect = ProductNameTextRect(this, NameCell, HasIcon).adjusted(0, 1, 0, -1);
        // 이름 앞 접두(→ · 평면 상대 경로)는 편집 대상이 아니다. 그리기와 같은 계산으로 그만큼 비킨다.
        bool Prefixed = false;
        if (EverythingPresentation() || FlatPrefixVisible()) {
            auto Font = QModelIndex(renameIndex_).siblingAtColumn(0).data(Qt::FontRole).value<QFont>();
            if (Font.family().isEmpty()) Font = font();
            const int Prefix = ProductNamePrefix(this, renameIndex_, QFontMetrics(Font), Rect.width()).width_;
            Rect.setLeft(Rect.left() + Prefix); Prefixed = Prefix > 0;
        }
        if (IsTwoLine()) Rect.setHeight(qMin(Rect.height(), renameEditor_->sizeHint().height()));
        Rect = Rect.intersected(grid_->viewport()->rect());
        if (!Rect.isValid()) { CancelRename(); return; }
        renameEditor_->setGeometry(Rect);
        if (auto* Frame = static_cast<RenameFrame*>(renameFrame_.data())) {
            // 1줄 보기에서는 셀이 그린 아이콘 칸까지 감싼다(아이콘 4 px 왼쪽부터). 접두가 있거나 2줄 보기면
            // 아이콘과 이름 사이에 편집하지 않는 글자 · 큰 아이콘이 있어 편집기만 감싼다.
            const bool WrapIcon = HasIcon && !recordGeometry_.twoLine && !Prefixed;
            const int IconSize = ListIconSize();
            const QRect IconSlot(NameCell.left() + 8 + recordGeometry_.sideMargin,
                qRound(recordGeometry_.block(NameCell).center().y() - IconSize / 2.0), IconSize, IconSize);
            const int Left = (WrapIcon ? IconSlot.left() : Rect.left()) - RenameFrameInset;
            const int Right = std::min(Rect.right() + RenameFrameInset, NameCell.right() - RenameFrameInset);
            const int Height = std::min(Rect.height(), std::max(RenameFrameHeight, renameEditor_->fontMetrics().height() + 4));
            QRect FrameRect(Left, 0, Right - Left + 1, Height);
            FrameRect.moveCenter(QPoint(FrameRect.center().x(), Rect.center().y()));
            FrameRect = FrameRect.intersected(grid_->viewport()->rect());
            Frame->setGeometry(FrameRect);
            Frame->SetIcon(WrapIcon ? Icon : QVariant{}, IconSlot.translated(-FrameRect.topLeft()));
        }
        return;
    }
    // A scrolled-away editor must not remain over a different file.
    CancelRename();
}

void CGridView::commitRename(int Direction)
{
    if (!renameResetKey_.isEmpty()) restoreRenameAfterReset();
    if (!renameEditor_ || renameSubmitting_ || renameAwaitingRefresh_ || !renameIndex_.isValid()) return;
    const auto Name = renameEditor_->text();
    renameDirection_ = Direction; renameNext_ = Name;
    renameNextIndex_ = !Direction && Name == renameOriginal_ ? renameIndex_ : QPersistentModelIndex{};
    if (Direction) {
        renameNext_.clear();
        const auto Visible = proxy_ ? proxy_->mapFromSource(renameIndex_) : QModelIndex(renameIndex_);
        const auto Current = view_->getRow(Visible);
        for (int Row = Current.rowIndex() + Direction; Row >= 0 && Row < view_->getRowCount(); Row += Direction) {
            const auto ItemRow = view_->getRow(Row);
            if (ItemRow.type() != Qtitan::GridRow::DataRow) continue;
            auto At = ItemRow.modelIndex(0);
            if (proxy_) At = proxy_->mapToSource(At);
            const auto Entry = model_->GetFileInfo(At);
            if (Entry && Entry->Name_ != "..") { renameNextIndex_ = At; renameNext_ = Entry->Name_; break; }
        }
        if (renameNextIndex_.isValid())
            if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->BeginInlineRenameOrder();
    }
    renameSubmitting_ = true; renameEditor_->setReadOnly(true);
    const auto Generation = renameGeneration_;
    if (Name == renameOriginal_) { finishRename(hc::ui::InlineRenameResult::Completed, Generation); return; }
    // Keep the displayed name in sync with the listing while the new name is pending.
    renameDraft_ = Name;
    renameEditor_->setText(renameOriginal_);
    const auto Handler = renameHandler_;
    Handler(renameIndex_, Name, [Guard = QPointer<CGridView>(this), Generation](hc::ui::InlineRenameResult Result) {
        if (Guard) Guard->finishRename(Result, Generation);
    });
}

void CGridView::finishRename(hc::ui::InlineRenameResult Result, quint64 Generation)
{
    using hc::ui::InlineRenameResult;
    if (Generation != renameGeneration_ || !renameEditor_) return;
    if (Result == InlineRenameResult::Detached) {
        // The list stays usable while the archive is rewritten. The next name is
        // selected but not edited: one change per archive runs at a time.
        const QPersistentModelIndex Target = renameDirection_ && renameNextIndex_.isValid() ? renameNextIndex_ : renameIndex_;
        clearRenameEditor();
        if (auto* Native = qobject_cast<CFSModel*>(model_)) Native->EndInlineRenameOrder();
        const auto Visible = proxy_ ? proxy_->mapFromSource(Target) : QModelIndex(Target);
        if (const auto Row = Visible.isValid() ? view_->getRow(Visible) : Qtitan::GridRow(); Row.isValid()) view_->setFocusedRowIndex(Row.rowIndex());
        EnsureKeyboardFocusOnView();
        return;
    }
    renameSubmitting_ = false; renameAwaitingRefresh_ = true;
    renameRetry_ = Result == InlineRenameResult::Failed;
    if (Result != InlineRenameResult::Completed) { renameNextIndex_ = renameIndex_; renameNext_ = renameOriginal_; }
    if (Result == InlineRenameResult::Cancelled) renameDirection_ = 0;
    // Keep keyboard focus during a refresh. If the listing is ready, hand it
    // to the adjacent editor before the next key is dispatched.
    continueRename();
}

void CGridView::continueRename()
{
    auto* Native = qobject_cast<CFSModel*>(model_);
    if (!Native || model_->GetCurrentPathWithRoot() != renameLocation_ || !isVisible()) { CancelRename(); return; }
    if (Native->IsLoading()) return;
    QModelIndex Target = renameNextIndex_;
    if (!Target.isValid() || model_->GetName(Target) != renameNext_) {
        Target = {};
        for (int Row = 0; !renameNext_.isEmpty() && Row < model_->rowCount(); ++Row)
            if (model_->GetName(model_->index(Row, 0)) == renameNext_) { Target = model_->index(Row, 0); break; }
    }
    const bool MoveHome = renameHomePending_;
    const auto Handler = renameHandler_;
    const auto SelectExtension = renameSelectExtension_;
    const bool Continue = renameDirection_ != 0 && !renameRetry_;
    const bool Retry = renameRetry_;
    const auto Draft = renameDraft_;
    clearRenameEditor();
    if (Target.isValid()) {
        if (Continue || Retry) {
            if (BeginRename(Target, SelectExtension, Handler)) {
                if (Retry) { renameEditor_->setText(Draft); selectRenameText(SelectExtension); }
                if (MoveHome) renameEditor_->home(false);
            }
        } else {
            const auto Visible = proxy_ ? proxy_->mapFromSource(Target) : Target;
            const auto Row = view_->getRow(Visible);
            if (Row.isValid()) view_->setFocusedRowIndex(Row.rowIndex());
        }
    }
    if (!renameEditor_) {
        Native->EndInlineRenameOrder();
        EnsureKeyboardFocusOnView();
    }
}

void CGridView::AdjustSizeToContents() const
{
    if (columnAdapter_) columnAdapter_->Request();

    CViewT::AdjustSizeToContents();
}

void CGridView::ConfigureColumns()
{
    QMainOpts Dialog(window()); Dialog.SetListView(this); Dialog.ShowListSettingsPage(); Dialog.exec();
}

hc::columns::ColumnProfile CGridView::ColumnProfile() const
{
    auto Shown = shownProfile();
    if (!wideBase_) return Shown;
    auto Base = *wideBase_;
    Base.mode_ = Shown.mode_;
    // 넓은 목록에서 더한 열로 정렬했으면 원래 세트에는 옮기지 않는다.
    if (std::all_of(Shown.sorts_.begin(), Shown.sorts_.end(), [&](const auto& Sort) {
        return std::any_of(Base.columns_.begin(), Base.columns_.end(), [&](const auto& Column) { return Column.id_ == Sort.columnId_; }); }))
        Base.sorts_ = Shown.sorts_;
    return Base;
}

std::function<ColumnView(const hc::columns::ColumnProfile&)> CGridView::columnBinder() const
{
    const auto* Model = qobject_cast<const CFSModel*>(model_);
    if (!wideWanted_ || flatProfile_ || everythingPresentation_ || !Model || Model->property("hc.git.columns").toBool() || Model->IsSearchResults()
        || hc::wfx::Mounts::Shared().Find(Model->WorkspaceLocation()))
        return [](const hc::columns::ColumnProfile& Profile) { return BindColumnProfile(Profile); };
    const int Extension = std::max(96, QFontMetrics(view_->options().columnFont(), grid_).horizontalAdvance(tr("확장자")) + 28);
    return [Extension, Id = wideWidthsOf_, Widths = wideWidths_](const hc::columns::ColumnProfile& Profile) {
        if (!hc::columns::CanWiden(Profile)) return BindColumnProfile(Profile);
        auto Wide = hc::columns::WideProfile(Profile, Extension);
        if (Id == Profile.id_)
            for (auto& Item : Wide.columns_) if (const auto Saved = Widths.constFind(Item.id_); Saved != Widths.cend()) Item.widths_[0] = *Saved;
        auto Binding = BindColumnProfile(Wide);
        Binding.base_ = std::make_shared<const hc::columns::ColumnProfile>(Profile);
        return Binding;
    };
}

void CGridView::SetWide(bool On)
{
    wideWanted_ = On;
    if (!model_ || !view_ || !columnAdapter_ || !columnAdapter_->Writable() || !view_->getColumnByModelColumn(0)) return;
    const auto Base = ColumnProfile();
    const auto Binding = columnBinder()(Base);
    if (bool(Binding.base_) == bool(wideBase_)) return;
    if (wideBase_) {
        wideWidthsOf_ = Base.id_; wideWidths_.clear();
        for (const auto& Column : shownProfile().columns_) wideWidths_[Column.id_] = Column.widths_[0];
    }
    CancelRename();
    ApplyColumnProfile(Base, ApplyReason::Wide);
    emit sigListPresentationChanged();
}

hc::columns::ColumnProfile CGridView::shownProfile() const
{
    auto Profile = columnAdapter_->Profile();
    QMap<QUuid, int> Positions;
    for (int Index = 0; Index < model_->columnCount(); ++Index)
        if (const auto* Column = view_->getColumnByModelColumn(Index)) Positions[QUuid(columnAdapter_->ColumnId(Index))] = Column->visualIndex();
    std::stable_sort(Profile.columns_.begin(), Profile.columns_.end(), [&](const auto& Left, const auto& Right) {
        return Positions.value(Left.id_, -1) < Positions.value(Right.id_, -1);
    });
    Profile.sorts_.clear();
    const auto Rules = view_->modelController()->sortRules();
    for (int Rule = 0; Rule < Rules->sortRulesCount(); ++Rule)
        for (int Index = 0; Index < model_->columnCount(); ++Index) {
            auto* Column = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index));
            if (Column && Rules->sortRule(Rule)->dataBinding == Column->dataBinding())
                Profile.sorts_.append({QUuid(columnAdapter_->ColumnId(Index)), Column->sortOrder() == Qtitan::SortDescending ? Qt::DescendingOrder : Qt::AscendingOrder});
        }
    return Profile;
}

bool CGridView::ApplyColumnProfile(const hc::columns::ColumnProfile& Profile, ApplyReason Reason)
{
    if (!model_ || !hc::columns::IsSupportedProfile(Profile) || (!restoringPresentation_ && columnAdapter_ && !columnAdapter_->Writable())) return false;
    const auto PreviousProfile = ColumnProfile();
    const auto Selected = CaptureSelection(); const auto Focus = CaptureFocus();
    if (Reason == ApplyReason::Sync) {
        automaticColumnsStop_.request_stop(); ++automaticColumnsGeneration_;
        if (automaticColumnsBase_ && automaticColumnsBase_->id_ == Profile.id_) automaticColumnsBase_ = Profile;
    }
    if (!restoringPresentation_ && !applyingAutoColumns_ && Reason == ApplyReason::Manual) {
        manualColumns_ = true; automaticColumnsBase_.reset(); automaticColumnsStop_.request_stop(); ++automaticColumnsGeneration_;
    }
    // 평면 보기 중 사용자가 세트를 직접 고르면 평면 세트 대신 그 세트를 쓴다(평면 상태는 유지).
    if (Reason == ApplyReason::Manual && !restoringPresentation_ && flatProfile_) { flatProfile_.reset(); flatSource_.clear(); }
    // 자동 · 1줄 · 2줄 선택은 넓은 목록이 정하지 않는다.
    if (Reason != ApplyReason::Wide) setColumnProfilePresentation(Profile);
    view_->beginUpdate();
    QScopedValueRollback GroupGuard(groupingProjection_, true);
    view_->deselectAll(); view_->setModel(nullptr); view_->removeColumns();
    auto Binding = columnBinder()(Profile);
    SetModel(model_, proxy_, &Binding);
    columnAdapter_->UseProfileWidths();
    columnAdapter_->Apply();
    view_->endUpdate();
    applyColumnProfileGrouping(PreviousProfile, Profile);
    groupingTimer_.start(0); RestoreSelection(Selected, Focus);
    return true;
}

void CGridView::setColumnProfilePresentation(const hc::columns::ColumnProfile& Profile)
{
    if (restoringPresentation_ || everythingPresentation_) return;
    listModeOverride_ = Profile.mode_ == hc::columns::LayoutMode::Details ? "one-line" : "two-line";
    nameBelowOverride_ = Profile.mode_ == hc::columns::LayoutMode::NameLast;
}

void CGridView::applyColumnProfileGrouping(const hc::columns::ColumnProfile& Previous, const hc::columns::ColumnProfile& Profile)
{
    if (restoringPresentation_) return;
    if (Previous.id_ == Profile.id_ && Previous.grouping_ != Profile.grouping_) {
        groupingBySet_.remove(Profile.id_); groupingBySetOrder_.removeAll(Profile.id_);
    }
    applySetGrouping(Profile);
}

bool CGridView::ApplyFlatProfile(const hc::columns::FlatProfile& Profile, const hc::columns::ColumnProfile& Origin, const QString& Source)
{
    auto* Model = qobject_cast<CFSModel*>(model_);
    if (!Model) return false;
    const auto Effective = hc::columns::ComposeFlatProfile(Profile, Origin);
    if (!hc::columns::IsSupportedProfile(Effective.columns_)) return false;
    flatProfile_ = Profile; flatSource_ = Source; flatOrigin_ = Origin;
    {
        const QScopedValueRollback Guard(applyingAutoColumns_, true);
        if (!ApplyColumnProfile(Effective.columns_, ApplyReason::Flat)) { flatProfile_.reset(); flatSource_.clear(); return false; }
    }
    flatPrefixDim_ = Effective.prefixDim_;
    Model->SetFlatPresentation(Effective.pathSort_, Effective.groupTitleLeaf_, Effective.groupOrderRecent_);
    flatTree_ = Effective.tree_; flatTreeLines_ = Effective.presentation_.treeLines_;
    flatSections_ = Effective.sections_; flatLeafTitles_ = Effective.presentation_.groupTitleLeaf_;
    flatChips_ = Effective.thumbnails_ && !Effective.sections_ && Effective.presentation_.tileFolderChip_;
    if (Effective.thumbnails_) thumbnailSizeOverride_ = Effective.presentation_.tileSize_;
    if (thumbnailModel_) thumbnailModel_->SetFlatPresentation(flatSections_, flatChips_, flatLeafTitles_);
    if (thumbnails_) thumbnails_->setSectionsEnabled(flatSections_);
    Model->SetFlatTree(Effective.tree_, Effective.presentation_.treeExpandLevel_, Effective.presentation_.treeFolderTotal_);
    if (Effective.thumbnails_) listModeOverride_ = "thumbnails";
    SetFlatPresentation(true);
    flatPrefix_ = Effective.prefix_;
    grid_->viewport()->update(); requestPresentation();
    emit sigListPresentationChanged(); emit sigViewSettingsChanged();
    return true;
}

bool CGridView::toggleFlatTreeAt(const QPoint& Position)
{
    auto* Model = qobject_cast<CFSModel*>(model_);
    if (!Model || !FlatTreeVisible()) return false;
    const auto Hit = grid_->hitInfo(Position);
    if (Hit.info() != Qtitan::GridHitInfo::Cell || Hit.modelIndex().column() != 0) return false;
    auto Source = Hit.modelIndex();
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (!Source.isValid() || Source.model() != model_ || !Source.data(CFSModel::FlatTreeExpanderRole).isValid()) return false;
    const int Depth = Source.data(CFSModel::FlatTreeDepthRole).toInt();
    const int Left = Hit.rect().left() + 8 + RecordGeometry().sideMargin + Depth * FlatTreeStep;
    if (Position.x() < Left || Position.x() >= Left + FlatTreeStep) return false;
    Model->SetFlatFolderExpanded(Source.row(), Model->FlatFolderCollapsed(Source.row()));
    return true;
}

bool CGridView::flatTreeKey(int Key)
{
    auto* Model = qobject_cast<CFSModel*>(model_);
    if (!Model || !FlatTreeVisible()) return false;
    // +/- 는 선택 명령(숫자 키패드)과 겹치므로 쓰지 않는다.
    if (Key != Qt::Key_Left && Key != Qt::Key_Right) return false;
    const auto Cursor = retrieveCursorIndex(); if (!Cursor.isValid()) return false;
    auto Source = Cursor;
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (!Source.isValid() || Source.model() != model_) return false;
    const int Row = Source.row();
    const bool Folder = Source.siblingAtColumn(0).data(CFSModel::FlatTreeExpanderRole).isValid();
    const bool Collapsed = Folder && Model->FlatFolderCollapsed(Row);
    if (Key == Qt::Key_Right && Folder && Collapsed) { Model->SetFlatFolderExpanded(Row, true); return true; }
    if (Key == Qt::Key_Left && Folder && !Collapsed) { Model->SetFlatFolderExpanded(Row, false); return true; }
    if (Key == Qt::Key_Left) {
        // 파일이거나 이미 접힌 폴더면 부모 폴더 행으로 커서를 옮긴다.
        const int Parent = Model->FlatTreeParent(Row);
        if (Parent < 0) return true;
        if (const auto Item = Model->GetFileInfo(Model->index(Parent, 0)); Item && Item->storageEntry_)
            RestoreSelection(CaptureSelection(), hc::workspace::SelectionKey(*Item->storageEntry_));
        return true;
    }
    return Key == Qt::Key_Right;
}

void CGridView::ClearFlatProfile()
{
    flatProfile_.reset(); flatSource_.clear(); flatPrefix_ = true; flatPrefixDim_ = true; flatTree_ = false;
    flatSections_ = flatChips_ = flatLeafTitles_ = false;
    if (thumbnailModel_) thumbnailModel_->SetFlatPresentation(false, false, false);
    if (thumbnails_) thumbnails_->setSectionsEnabled(false);
    if (auto* Model = qobject_cast<CFSModel*>(model_)) { Model->SetFlatPresentation(true, false, false); Model->SetFlatTree(false); }
}

QJsonObject CGridView::CaptureWorkspaceView() const
{
    QJsonArray Columns;
    for (int Index = 0; Index < model_->columnCount(); ++Index)
        if (auto* Column = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index)))
        {
            int Priority = -1;
            const auto Rules = view_->modelController()->sortRules();
            for (int Rule = 0; Rule < Rules->sortRulesCount(); ++Rule)
                if (Rules->sortRule(Rule)->dataBinding == Column->dataBinding()) { Priority = Rule; break; }
            Columns.append(QJsonObject{{"id", columnAdapter_->ColumnId(Index)}, {"position", Column->visualIndex()},
                {"sort", int(Column->sortOrder())}, {"priority", Priority}});
        }
    const auto Proxy = qobject_cast<CFSProxyModel*>(proxy_);
    auto Layout = columnAdapter_->WorkspaceLayout();
    if (wideBase_) {
        // 저장하는 열 순서와 폭은 넓은 목록을 걷었을 때의 것이다.
        const auto Base = ColumnProfile();
        Columns = {};
        for (int Position = 0; Position < Base.columns_.size(); ++Position) {
            int Priority = -1; auto Order = Qtitan::SortNone;
            for (int Rule = 0; Rule < Base.sorts_.size(); ++Rule) if (Base.sorts_[Rule].columnId_ == Base.columns_[Position].id_) {
                Priority = Rule; Order = Base.sorts_[Rule].order_ == Qt::DescendingOrder ? Qtitan::SortDescending : Qtitan::SortAscending; break;
            }
            Columns.append(QJsonObject{{"id", hc::columns::IdText(Base.columns_[Position].id_)}, {"position", Position}, {"sort", int(Order)}, {"priority", Priority}});
        }
        QJsonObject Widths;
        for (int Mode = 0; Mode < 3; ++Mode) {
            QJsonObject Values;
            for (const auto& Column : Base.columns_) Values[hc::columns::IdText(Column.id_)] = hc::view::EncodeWidth(Column.widths_[Mode]);
            Widths[hc::columns::ModeName(static_cast<hc::columns::LayoutMode>(Mode))] = Values;
        }
        Layout["profiles"] = Widths;
    }
    Layout["manualSelection"] = manualColumns_;
    if (automaticColumnsBase_) Layout["automaticBase"] = hc::columns::EncodeProfile(*automaticColumnsBase_);
    if (columnAdapter_->Writable()) Layout["definition"] = hc::columns::EncodeProfile(ColumnProfile());
    QJsonArray GroupMemory;
    for (const auto& Id : groupingBySetOrder_) if (groupingBySet_.contains(Id) && GroupMemory.size() < 16)
        GroupMemory.append(QJsonObject{{"set", hc::columns::IdText(Id)}, {"grouping", hc::columns::EncodeGrouping(groupingBySet_[Id].isEmpty() ? hc::columns::GroupingState{} : groupingBySet_[Id].front())}, {"levels", hc::columns::EncodeGroupingLevels(groupingBySet_[Id])}});
    return {{"groupingLevelsV1", hc::columns::EncodeGroupingLevels(groupingLevels_)}, {"groupingBySetV1", GroupMemory}, {"groupingV1", unsupportedGrouping_.isEmpty() ? hc::columns::EncodeGrouping(grouping_) : unsupportedGrouping_}, {"listPresentation", capturePresentation()}, {"mode", "details"}, {hc::columns::WorkspaceKey, Layout}, {"columnOrderV2", Columns},
        {"hiddenSystem", Proxy && Proxy->GetHiddenSystem()}, {"search", Proxy ? Proxy->Search() : QString{}}, {"searchMatch", Proxy ? Proxy->SearchMatch() : QString{}}};
}

namespace {
std::optional<hc::columns::ColumnProfile> workspaceDefinition(const QJsonObject& Layout, const QString& Pane)
{
    const auto Definition = Layout.isEmpty() ? hc::settings::AppSettings().Read(hc::settings::Section::Columns).toObject()
        .value("ColumnsV2/Defaults/" + Pane).toObject() : Layout.value("definition").toObject();
    auto Profile = hc::columns::DecodeProfile(Definition);
    return Profile && hc::columns::IsSupportedProfile(*Profile) ? Profile : std::nullopt;
}
}

bool CGridView::SetWorkspaceModel(CFsModelT* Source, QAbstractProxyModel* Proxy, const QJsonObject& Workspace)
{
    const auto Profile = workspaceDefinition(Workspace.value(hc::columns::WorkspaceKey).toObject(), columnAdapter_->PaneKey());
    auto Columns = Profile ? BindColumnProfile(*Profile) : TyStColumnMgr::GetInstance()->GetColumnView(0);
    SetModel(Source, Proxy, &Columns);
    if (Profile) columnAdapter_->UseProfileWidths();
    return Profile.has_value();
}

void CGridView::RestoreWorkspaceView(const QJsonObject& View, bool DefinitionBound)
{
    // 저장된 폭과 순서는 원래 세트의 것이다. 넓은 목록은 복원을 마친 뒤 다시 덧씌운다.
    const bool Wide = std::exchange(wideWanted_, false);
    if (wideBase_) { wideWanted_ = Wide; SetWide(false); }
    const auto Again = qScopeGuard([this, Wide] { if (Wide) SetWide(true); });
    QScopedValueRollback RestoreGuard(restoringPresentation_, true);
    const auto SavedGrouping = View.value("groupingV1").toObject();
    const auto DecodedGrouping = hc::columns::DecodeGrouping(SavedGrouping);
    if (DecodedGrouping) { grouping_ = *DecodedGrouping; unsupportedGrouping_ = {}; }
    else { grouping_ = {}; unsupportedGrouping_ = SavedGrouping; }
    groupingLevels_ = grouping_.enabled_ ? QVector<hc::columns::GroupingState>{grouping_} : QVector<hc::columns::GroupingState>{};
    if (View.contains("groupingLevelsV1")) if (const auto Levels = hc::columns::DecodeGroupingLevels(View["groupingLevelsV1"])) {
        groupingLevels_ = *Levels; grouping_ = Levels->isEmpty() ? hc::columns::GroupingState{} : Levels->front();
    }
    const auto Layout = View.value(hc::columns::WorkspaceKey).toObject();
    manualColumns_ = Layout["manualSelection"].toBool(Layout.contains("definition"));
    automaticColumnsBase_ = hc::columns::DecodeProfile(Layout["automaticBase"].toObject());
    automaticColumnsSignature_.clear(); automaticColumnsStop_.request_stop(); ++automaticColumnsGeneration_;
    if (!DefinitionBound) {
        if (const auto Profile = workspaceDefinition(Layout, columnAdapter_->PaneKey()))
            DefinitionBound = ApplyColumnProfile(*Profile);
    }
    if (!DefinitionBound || !Layout.isEmpty()) columnAdapter_->RestoreWorkspaceLayout(View);
    groupingBySet_.clear(); groupingBySetOrder_.clear();
    for (const auto& Value : View["groupingBySetV1"].toArray()) {
        const auto Item = Value.toObject(); const QUuid Id(Item["set"].toString());
        const auto Saved = hc::columns::DecodeGrouping(Item["grouping"].toObject());
        if (Id.isNull() || !Item["grouping"].isObject() || !Saved || groupingBySet_.contains(Id) || groupingBySetOrder_.size() >= 16) continue;
        auto Levels = Saved->enabled_ ? QVector<hc::columns::GroupingState>{*Saved} : QVector<hc::columns::GroupingState>{};
        if (Item.contains("levels")) { const auto Decoded = hc::columns::DecodeGroupingLevels(Item["levels"]); if (!Decoded) continue; Levels = *Decoded; }
        groupingBySet_[Id] = Levels; groupingBySetOrder_.append(Id);
    }
    if (!View.contains("groupingBySetV1") && View.contains("groupingV1") && DecodedGrouping) rememberGrouping();
    const auto Profile = ColumnProfile();
    if ((Layout.isEmpty() || View.contains("groupingBySetV1")) && DecodedGrouping) applySetGrouping(Profile);
    else if (Profile.grouping_ && hc::columns::ValidateGrouping(Profile).isEmpty()) {
        expandPolicy_ = Profile.grouping_->expand_; hideGroupedColumn_ = Profile.grouping_->hideGroupedColumn_;
    }
    QList<QJsonObject> Sorted;
    for (const auto& Value : View.value("columnOrderV2").toArray()) Sorted.append(Value.toObject());
    std::stable_sort(Sorted.begin(), Sorted.end(), [](const auto& A, const auto& B) {
        return A.value("priority").toInt(-1) < B.value("priority").toInt(-1);
    });
    view_->beginUpdate();
    if (!Sorted.isEmpty())
        for (int Index = 0; Index < model_->columnCount(); ++Index)
            if (auto* Column = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index))) Column->setSortOrder(Qtitan::SortNone);
    for (const auto& Value : Sorted)
        for (int Index = 0; Index < model_->columnCount(); ++Index)
        {
            if (columnAdapter_->ColumnId(Index) != Value.value("id").toString()) continue;
            auto* Column = static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index));
            if (!Column) continue;
            const auto Position = Value.value("position").toInt(-1);
            if (Position >= 0 && Position < model_->columnCount()) Column->setVisualIndex(Position);
            const auto Sort = Value.value("sort").toInt(-1);
            if (Sort == Qtitan::SortAscending || Sort == Qtitan::SortDescending)
                Column->setSortOrder(static_cast<Qtitan::SortOrder>(Sort), hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["sortNumericAware"].toBool(hc::defaults::DefaultValue("general/sortNumericAware").toBool()));
        }
    view_->endUpdate();
    columnSortTimer_.stop();
    if (auto* Model = qobject_cast<CFSModel*>(model_)) Model->SetColumnSorts(shownProfile().sorts_);
    restorePresentation(View); groupingTimer_.start(0);
    if (auto* Proxy = qobject_cast<CFSProxyModel*>(proxy_))
    { Proxy->SetHiddenSystem(View.value("hiddenSystem").toBool()); Proxy->SetSearch(View.value("search").toString(), View.value("searchMatch").toString()); }
}

QStringList CGridView::CaptureSelection() const
{
    if (GroupingActive()) return groupedSelection_.values();
    QStringList Result;
    for (const auto& Index : SelectedSourceIndexes()) {
        const auto Key = sourceSelectionKey(Index); if (!Key.isEmpty()) Result.append(Key);
    }
    return Result;
}

QString CGridView::CaptureFocus() const
{
    if (!model_ || !view_) return {};
    const auto Row = view_->focusedRow(); if (!Row.isValid()) return {};
    if (Row.type() == Qtitan::GridRow::GroupRow) return "@group:" + hc::columns::NativeGroupKey(view_->modelController(), Row.modelGroup());
    return sourceSelectionKey(Row.modelIndex(0));
}

QJsonObject CGridView::CaptureScrollState() const
{
    if (!view_ || !model_) return {};
    auto* Layout = static_cast<Qtitan::GridViewBase*>(view_)->layout(); Layout->getModelHeight();
    const int Scroll = view_->verticalScrollBar()->value();
    auto State = QJsonObject{{"version", 1}, {"y", Scroll}, {"x", view_->horizontalScrollBar()->value()}};
    if (!view_->getRowCount()) return State;
    int Low = 0, High = view_->getRowCount();
    while (Low + 1 < High) {
        const int Middle = (Low + High) / 2;
        if (Layout->getRowScrollPos(Middle) <= Scroll) Low = Middle; else High = Middle;
    }
    const auto Row = view_->getRow(Low);
    const bool Group = Row.type() == Qtitan::GridRow::GroupRow;
    State["kind"] = Group ? "group" : "entry";
    State["anchor"] = Group ? hc::columns::NativeGroupKey(view_->modelController(), Row.modelGroup()) : sourceSelectionKey(Row.modelIndex(0));
    State["offset"] = Scroll - Layout->getRowScrollPos(Low);
    return State;
}

void CGridView::RestoreScrollState(const QJsonObject& State)
{
    if (State.isEmpty() || !view_ || !model_) return;
    auto* Layout = static_cast<Qtitan::GridViewBase*>(view_)->layout(); Layout->updateLayout(); Layout->getModelHeight();
    int Position = -1;
    const auto Anchor = State["anchor"].toString();
    if (State["kind"] == QJsonValue("group")) {
        for (const auto& Group : view_->modelController()->groupRows()) if (hc::columns::NativeGroupKey(view_->modelController(), &Group) == Anchor) { Position = Group.rowIndex; break; }
    } else if (!Anchor.isEmpty()) {
        QModelIndex Source;
        if (const auto* Native = qobject_cast<const CFSModel*>(model_); Native && Native->HasSelectionRowLookup())
            Source = Native->IndexForSelectionKey(Anchor);
        else for (const auto& Index : SelectionCandidates()) {
            if (sourceSelectionKey(Index) == Anchor) { Source = Index; break; }
        }
        const auto Visible = proxy_ ? proxy_->mapFromSource(Source) : Source;
        const auto Row = view_->getRow(Visible); if (Row.isValid()) Position = Row.rowIndex();
    }
    int Scroll = State["y"].toInt();
    if (Position >= 0 && Position < view_->getRowCount()) {
        const auto Row = view_->getRow(Position);
        const int Offset = State["kind"] == "focus" ? State["offset"].toInt() : std::clamp(State["offset"].toInt(), 0, (std::max)(0, Layout->calculateGridRowLength(Row, false) - 1));
        Scroll = Layout->getRowScrollPos(Position) + Offset;
    }
    view_->verticalScrollBar()->setValue(Scroll); view_->horizontalScrollBar()->setValue(State["x"].toInt());
}

void CGridView::RestoreSelection(const QStringList& Selection, const QString& Focus)
{
    if (!model_ || !view_) return;
    // A saved file index can resolve to its group header before the queued
    // grouping projection expands the rows. Finish that projection first.
    if (groupingTimer_.isActive() && !groupingProjection_ && !groupingUpdateDepth_) applyGrouping();
    // An explicit cursor move must also replace focus saved by an in-flight
    // reset/column update, or its completion can move back to the previous file.
    if (!Focus.isEmpty()) {
        if (!resetPath_.isEmpty()) resetFocus_ = Focus;
        if (groupingUpdateDepth_ > 0) queryFocus_ = Focus;
    }
    const QSet<QString> Keys(Selection.begin(), Selection.end());
    const auto Previous = groupedSelection_;
    QScopedValueRollback Guard(groupingProjection_, true);
    view_->beginUpdate(); view_->deselectAll();
    if (GroupingActive()) groupedSelection_.clear();
    int FocusRow = -1; QModelIndex FocusIndex;
    QVector<int> SelectedRows;
    QModelIndexList Candidates;
    if (const auto* Native = qobject_cast<const CFSModel*>(model_); Native && Native->HasSelectionRowLookup()) {
        auto Wanted = Keys;
        if (!Focus.isEmpty() && !Focus.startsWith("@group:")) Wanted.insert(Focus);
        for (const auto& Key : Wanted) {
            const auto Source = Native->IndexForSelectionKey(Key);
            if (Source.isValid() && (!proxy_ || proxy_->mapFromSource(Source).isValid())) Candidates.append(Source);
        }
    } else if (!Keys.isEmpty() || (!Focus.isEmpty() && !Focus.startsWith("@group:"))) Candidates = SelectionCandidates();
    for (const auto& Source : Candidates) {
        const auto Key = sourceSelectionKey(Source);
        const bool Selected = !Key.isEmpty() && Keys.contains(Key);
        if (!Selected && Key != Focus) continue;
        const auto Visible = proxy_ ? proxy_->mapFromSource(Source) : Source;
        if (Selected && GroupingActive()) groupedSelection_.insert(Key);
        const auto Row = view_->getRow(Visible); if (!Row.isValid()) continue;
        if (Selected && Row.type() == Qtitan::GridRow::DataRow) SelectedRows.append(Row.rowIndex());
        if (!Key.isEmpty() && Key == Focus) { FocusRow = Row.rowIndex(); FocusIndex = Visible; }
    }
    if (Focus.startsWith("@group:")) for (const auto& Group : view_->modelController()->groupRows())
        if (hc::columns::NativeGroupKey(view_->modelController(), &Group) == Focus.mid(7)) { FocusRow = Group.rowIndex; break; }
    std::sort(SelectedRows.begin(), SelectedRows.end());
    const auto* First = view_->getFirstColumn(); const auto* Last = view_->getLastColumn();
    for (int At = 0; At < SelectedRows.size();) {
        const int Start = SelectedRows[At]; int End = Start;
        while (++At < SelectedRows.size() && SelectedRows[At] == End + 1) End = SelectedRows[At];
        view_->selectRange(Start, End, First ? First->index() : -1, Last ? Last->index() : -1, Qtitan::Select);
    }
    view_->endUpdate();
    if (FocusIndex.isValid()) FocusRow = view_->getRow(FocusIndex).rowIndex();
    if (FocusRow >= 0) view_->setFocusedRowIndex(FocusRow);
    if (GroupingActive() && Previous != groupedSelection_) emit sigSelectionIdentityChanged();
    selectionSummaryTimer_.start(0);
}

CGridView::ListPosition CGridView::CursorPosition() const
{
    // 묶어 보기는 머리글 줄이 섞여 하나씩 세야 한다. 큰 목록에서 커서를 옮길 때마다 세지 않는다.
    constexpr int CountedRows = 5000;
    if (!view_ || !model_) return {};
    const auto* Native = qobject_cast<const CFSModel*>(model_);
    const int Count = view_->getRowCount(), Current = view_->focusedRowIndex();
    if (!Native || !Count || Current < 0) return {};
    const auto Parent = [&](int Row) {
        const auto At = view_->getRow(Row).modelIndex(0);
        const auto Item = Native->GetFileInfo(proxy_ ? proxy_->mapToSource(At) : At);
        return Item && Item->Name_ == "..";
    };
    if (!GroupingActive()) {
        const int First = Parent(0) ? 1 : 0;
        return Current < First ? ListPosition{} : ListPosition{Current - First + 1, Count - First};
    }
    if (Count > CountedRows) return {};
    ListPosition Result;
    for (int Row = 0; Row < Count; ++Row) {
        if (view_->getRow(Row).type() != Qtitan::GridRow::DataRow || Parent(Row)) continue;
        ++Result.total_;
        if (Row == Current) Result.current_ = Result.total_;
    }
    return Result.current_ ? Result : ListPosition{};
}

bool CGridView::StepCursor(int Delta)
{
    const auto* Native = qobject_cast<const CFSModel*>(model_);
    if (!view_ || !Native || !Delta) return false;
    const int Count = view_->getRowCount(), Step = Delta > 0 ? 1 : -1;
    for (int Row = view_->focusedRowIndex() + Step; Row >= 0 && Row < Count; Row += Step) {
        const auto Item = view_->getRow(Row);
        if (Item.type() != Qtitan::GridRow::DataRow) continue;
        const auto Visible = Item.modelIndex(0);
        const auto Entry = Native->GetFileInfo(proxy_ ? proxy_->mapToSource(Visible) : Visible);
        if (!Entry || Entry->Name_ == "..") continue;
        view_->setFocusedRowIndex(Row); view_->scrollToIndex(Visible, false);
        return true;
    }
    return false;
}

void CGridView::RemoveSelection(const QStringList& Selection)
{
    const QSet<QString> Keys(Selection.begin(), Selection.end());
    const auto Remove = [&Keys](QStringList& List) { List.removeIf([&Keys](const QString& Key) { return Keys.contains(Key); }); };
    // A provider refresh may already have saved the selection for restoration.
    // Remove completed entries there as well, so they cannot reappear after reset.
    Remove(resetSelection_); Remove(querySelection_);
    if (model_) model_->setProperty("hc.selectAllEntries", false);
    // Loading keeps the old rows visible until the new snapshot is published.
    // Clear those marks too, before modelAboutToBeReset captures them again.
    auto Current = CaptureSelection(); Remove(Current);
    RestoreSelection(Current, CaptureFocus());
}

void CGridView::showColumnStatus()
{
    columnStatus_->setText(columnStatusText_); columnStatus_->setToolTip(columnStatusText_); positionColumnStatus();
    columnStatus_->parentWidget()->setVisible(true); columnStatus_->parentWidget()->raise();
    if (const auto* Model = qobject_cast<CFSModel*>(model_); Model && Model->NetworkSortPartial() && !networkStatusHide_.isActive())
        networkStatusHide_.start();
}

void CGridView::EnsureKeyboardFocusOnView() const
{
    if( view_ == nullptr )
        return;

    if (renameEditor_ && renameEditor_->isVisible()) { renameEditor_->setFocus(Qt::OtherFocusReason); return; }
    if (IsThumbnailMode()) { thumbnails_->listView()->setFocus(Qt::MouseFocusReason); return; }
    grid_->setFocus( Qt::MouseFocusReason );
    grid_->viewport()->setFocus( Qt::MouseFocusReason );
    grid_->viewport()->raise();
    grid_->viewport()->activateWindow();

    // Focus restoration must not navigate: group headers/pinned rows make a
    // down/up pair non-invertible, and each move also starts a preview selection
    // request. Qtitan restores the active primitive on FocusIn; retain it and
    // use the view root only when its row primitive was retired by a relayout.
    if (auto* Control = qobject_cast<Qtitan::GraphicControl*>(grid_->viewport()); Control && !Control->focusedGP())
        Control->setFocusGP(Control->activeGP() ? Control->activeGP() : Control->rootPrimitive());

    CViewT::EnsureKeyboardFocusOnView();
}

nsHC::TySpFileSource CGridView::SelectRowOnCurrentTab( const QModelIndex& SrcIndex, bool IsMoveDown, bool& IsSelected )
{
    // TODO: 각 패널의 하단에 선택된 항목 수 및 크기 등에 대해 갱신해야 한다.
    // State 에 저장된 항목들 갱신

    if( view_ == nullptr )
        return {};
    if (IsGroupFocused()) {
        if (IsMoveDown) view_->navigateDown(Qt::ControlModifier);
        return {};
    }
    if (!SrcIndex.isValid()) return {};
    const auto Row = view_->getRow( SrcIndex );
    if (!Row.isValid() || Row.type() != Qtitan::GridRow::DataRow) return {};
    const auto ModelIndex = proxy_ != nullptr ? proxy_->mapToSource( SrcIndex ) : SrcIndex;
    nsHC::TySpFileSource Info = model_->GetFileInfo( ModelIndex );

    const auto Marked = [&](bool Selected) {
        IsSelected = Selected;
        if (Selected && (Info->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) && !Info->directorySize_.has_value()
            && hc::settings::AppSettings().CommittedObject()["options"].toObject()["folderSizeOnSpace"].toBool(hc::defaults::DefaultValue("options/folderSizeOnSpace").toBool()))
            if (auto* Native = qobject_cast<CFSModel*>(model_)) Native->RequestDirectorySizes({ModelIndex});
    };
    const bool Selectable = Info && Info->Name_ != "..";
    if (!Selectable || !GroupingActive()) {
        hc::ui::FileRowSelection(view_).ToggleAndAdvance(Row, Selectable, IsMoveDown, Marked);
        return Selectable ? Info : nullptr;
    }
    const auto Key = sourceSelectionKey(ModelIndex); if (Key.isEmpty()) return {};
    IsSelected = !groupedSelection_.contains(Key);
    if (IsSelected) groupedSelection_.insert(Key); else groupedSelection_.remove(Key);
    {
        QScopedValueRollback Guard(groupingProjection_, true);
        view_->selectRow(Row.rowIndex(), IsSelected ? Qtitan::Select : Qtitan::Unselect);
    }
    emit sigSelectionIdentityChanged(); selectionSummaryTimer_.start(0);
    Marked(IsSelected);
    if (IsMoveDown) view_->navigateDown(Qt::ControlModifier);
    return Info;
}

bool CGridView::invertSelectionAlongNavigation(QKeyCombination Key)
{
    if (!hc::ui::FileRowSelection::NavigationKey(Key)) return false;
    const auto Range = [this](int First, int Last, Qtitan::SelectionOperation Op) { selectVisibleFileRange(First, Last, Op); };
    if (!IsThumbnailMode()) {
        hc::ui::FileRowSelection(view_).InvertAlongNavigation(Key, Range);
        return true;
    }
    const int Before = thumbnails_->listView()->currentIndex().row();
    if (Before < 0) return true;
    {
        QScopedValueRollback Guard(forwardingSelectionNavigation_, true);
        QKeyEvent Move(QEvent::KeyPress, Key.key(), Qt::NoModifier);
        QApplication::sendEvent(thumbnails_->listView(), &Move);
    }
    hc::ui::FileRowSelection::InvertMovedRows(Key, Before, thumbnails_->listView()->currentIndex().row(),
        thumbnailModel_->rowCount(), Range);
    return true;
}

void CGridView::selectVisibleFileRange(int First, int Last, Qtitan::SelectionOperation Operation)
{
    const bool Tiles = IsThumbnailMode();
    hc::ui::FileRowSelection(view_).SelectRange(First, Last, Operation, [this](const QModelIndex& Index) {
        const auto Source = proxy_ ? proxy_->mapToSource(Index) : Index;
        const auto Info = model_->GetFileInfo(Source);
        return Info && Info->Name_ != "..";
    }, [this, Tiles](int I) { return Tiles ? view_->getRow(thumbnailModel_->SourceIndex(I)) : view_->getRow(I); });
    model_->setProperty("hc.selectAllEntries", false);
    selectionSummaryTimer_.start(0);
}

void CGridView::queueSelectionKey(QKeyCombination Key)
{
    if (!model_) return;
    if (pendingSelectionKeys_.isEmpty() && !processingSelectionKey_) {
        selectionKeyModel_ = model_;
        selectionKeyLocation_ = model_->property("hc.snapshotLocation").toString();
    }
    pendingSelectionKeys_.append(Key); syncSelectionInputActivity();
    drainSelectionKeys();
}

void CGridView::drainSelectionKeys()
{
    // COM and Qtitan can pump native input during command dispatch. A nested
    // repeat must resolve its file index after the preceding cursor move.
    if (processingSelectionKey_) return;
    QPointer<CGridView> Alive(this);
    processingSelectionKey_ = true;
    const auto Finish = qScopeGuard([Alive] {
        if (Alive) { Alive->processingSelectionKey_ = false; Alive->syncSelectionInputActivity(); }
    });
    while (!pendingSelectionKeys_.isEmpty()) {
        if (!panelActive_ || IsEditing() || !model_ || model_ != selectionKeyModel_
            || model_->property("hc.snapshotLocation").toString() != selectionKeyLocation_) {
            pendingSelectionKeys_.clear(); selectionKeyTimer_.stop(); return;
        }
        const auto* Native = qobject_cast<CFSModel*>(model_);
        if (groupingProjection_ || groupingReset_ || groupingUpdateDepth_ || groupInteractionPending_
            || (Native && !Native->CanUseSnapshot())) {
            selectionKeyTimer_.start(); return;
        }
        const auto Key = pendingSelectionKeys_.takeFirst();
        QKeyEvent Event(QEvent::KeyPress, Key.key(), Key.keyboardModifiers());
        if (!TyStCommandMgr::GetInstance()->ProcessKeyPressEvent(this, &Event, retrieveCursorIndex()))
            invertSelectionAlongNavigation(Key);
        if (!Alive) return;
    }
    selectionKeyTimer_.stop();
}

void CGridView::applyNavigationKey()
{
    const auto Key = std::exchange(pendingNavigationKey_, 0);
    const auto* Native = qobject_cast<CFSModel*>(model_);
    if (!Key || !panelActive_ || IsEditing() || !Native || Native->IsLoading() || Native->LastNavigationError()
        || Native->HasPlaceholder() || Native->DirectoryGeneration() != navigationKeyGeneration_) return;

    // Navigation completion has already positioned the cursor in the new list.
    if (IsThumbnailMode()) {
        QKeyEvent Event(QEvent::KeyPress, Key, Qt::NoModifier);
        QApplication::sendEvent(thumbnails_->listView(), &Event);
    } else if (Key == Qt::Key_Down) view_->navigateDown(Qt::NoModifier);
    else view_->navigateUp(Qt::NoModifier);
}

void CGridView::finishSelectionInput()
{
    selectionHeldKey_ = 0;
    syncSelectionInputActivity();
}

void CGridView::syncSelectionInputActivity()
{
    if (auto* Native = qobject_cast<CFSModel*>(model_))
        Native->SetSelectionInputActive(selectionHeldKey_ != 0 || processingSelectionKey_ || !pendingSelectionKeys_.isEmpty());
}

bool CGridView::RightClickOpensShellMenu()
{
    const auto Panel = hc::settings::AppSettings().Read(hc::settings::Section::General).toObject()["filePanel"].toObject();
    return Panel["rightClickMenu"].toString(hc::defaults::DefaultValue("general/filePanel/rightClickMenu").toString()) == "shell";
}

QModelIndex CGridView::ViewIndex(const QModelIndex& Source) const
{
    auto At = Source;
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(At.model())) At = Proxy->mapToSource(At);
    if (!At.isValid() || At.model() != model_) return {};
    return proxy_ ? proxy_->mapFromSource(At) : At;
}

bool CGridView::ShowsHiddenItems() const
{
    bool Shown = false;
    if (proxy_) QMetaObject::invokeMethod(proxy_, "GetHiddenSystem", qReturnArg(Shown));
    return Shown;
}

QPoint CGridView::anchorInViewport(const QModelIndex& Source, QWidget*& Viewport)
{
    Viewport = grid_->viewport();
    QPoint Anchor(8, 8);
    if (IsThumbnailMode()) {
        Viewport = thumbnails_->listView()->viewport();
        const auto Rect = thumbnails_->listView()->visualRect(thumbnails_->listView()->currentIndex());
        if (Rect.isValid()) Anchor = Rect.bottomLeft();
    } else if (Source.isValid() && Source.model() == model_) {
        const auto Visible = proxy_ ? proxy_->mapFromSource(Source) : Source;
        const auto Row = view_->getRow(Visible);
        if (Row.isValid()) {
            view_->scrollToIndex(Visible, false);
            for (const auto& Hit : grid_->hitInfoAll())
                if (Hit.info() == GridHitInfo::Cell && Hit.row().rowIndex() == Row.rowIndex() && Hit.modelIndex().column() == 0) {
                    Anchor = Hit.rect().bottomLeft(); break;
                }
        }
    }
    Anchor.setX(qBound(0, Anchor.x(), qMax(0, Viewport->width() - 1)));
    Anchor.setY(qBound(0, Anchor.y(), qMax(0, Viewport->height() - 1)));
    return Anchor;
}

QPoint CGridView::MenuAnchor(const QModelIndex& Index)
{
    auto Source = Index.isValid() ? Index : retrieveCursorIndex();
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    QWidget* Viewport = nullptr;
    const auto Local = anchorInViewport(Source, Viewport);
    return Viewport->mapToGlobal(Local);
}

bool CGridView::ShowContextMenu(const QModelIndex& Index, MenuOrigin Origin, bool Shell)
{
    const auto Pointer = std::exchange(contextGlobal_, QPoint{});
    if (IsEditing() || !model_) return false;
    // 키보드는 커서 행 기준이고, 마우스는 누른 행(빈 영역이면 폴더 배경) 기준이다.
    auto Source = Index.isValid() || Origin == MenuOrigin::Mouse ? Index : retrieveCursorIndex();
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (Source.isValid() && Source.model() != model_) return false;
    if (Shell) {
        const bool Shown = ShowShellMenu(Source.isValid() ? ViewIndex(Source) : QModelIndex{}, Origin == MenuOrigin::Mouse);
        if (Origin == MenuOrigin::Keyboard) keyboardMenuClosed_.start();
        return Shown;
    }
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    if (!Bridge) return false;
    const auto Item = Source.isValid() ? model_->GetFileInfo(Source) : nsHC::TySpFileSource{};
    bool Background = !Item || Item->Name_ == "..";
    if (Origin == MenuOrigin::Mouse && !Background && !IsSourceSelected(Source)) {
        // 보이는 대상과 실행 대상을 맞춘다(6절): 선택 밖의 행은 선택을 풀고 그 행을 커서 행으로 둔다.
        const auto Key = sourceSelectionKey(Source);
        const auto Before = CaptureSelection();
        if (!Key.isEmpty()) {
            if (!Before.isEmpty())
                if (auto* Selection = hc::ui::ItemSelectionController::For(this)) Selection->RememberPrevious(Before);
            RestoreSelection({}, Key);
            if (!Before.isEmpty())
                if (auto* Window = qobject_cast<QMainWindow*>(window()))
                    Window->statusBar()->showMessage(tr("선택한 %1개 대신 이 항목을 대상으로 합니다. '이전 선택 복원'으로 되돌릴 수 있습니다.").arg(Before.size()), 6000);
        }
    }
    const auto Anchor = Origin == MenuOrigin::Mouse ? (Pointer.isNull() ? QCursor::pos() : Pointer) : MenuAnchor(Source);
    // 키보드로 열 때 선택이 있으면 커서가 ".."이어도 선택을 대상으로 한다.
    if (Origin == MenuOrigin::Keyboard && Background && !SelectedSourceIndexes().isEmpty()) { Background = false; Source = {}; }
    viewClickTimer_.stop();
    const QPointer<CGridView> Alive(this);
    bool Shown = false;
    Bridge->RunFrom(this, [&](CommandWindow*) {
        Shown = Bridge->ExecFileContextMenu(this, Source, Background, Anchor, Origin == MenuOrigin::Keyboard);
    });
    if (Alive && Origin == MenuOrigin::Keyboard) keyboardMenuClosed_.start();
    return Shown;
}

QList<QPair<QString, std::function<void()>>> CGridView::shellExtras(const QStringList& Paths, const QModelIndex& Source) const
{
    // 오디오 파일 하나면 셸 메뉴 맨 위에 "오디오 재생"을 둔다(재생/일시정지 명령과 같은 동작).
    ShellMenuExtras Extras;
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    if (Bridge && Bridge->Audio() && Paths.size() == 1 && Source.isValid() && Source.model() == model_)
        if (const auto Item = model_->GetFileInfo(Source); Item && Item->storageEntry_
            && Bridge->Audio()->CanPlay(*Item->storageEntry_)) {
            CmpPanel* Panel = nullptr;
            for (auto* Parent = parent(); Parent && !Panel; Parent = Parent->parent()) Panel = qobject_cast<CmpPanel*>(Parent);
            if (Panel) Extras.append({tr("오디오 재생"), [Bridge = QPointer<CommandUiBridge>(Bridge), Panel = QPointer<CmpPanel>(Panel), Source = QPersistentModelIndex(Source)] {
                if (Bridge && Panel && Source.isValid()) Bridge->RunFrom(Panel, [&](CommandWindow*) { Bridge->StartAudioPreview(Panel, Source); });
            }});
        }
    return Extras;
}

bool CGridView::OpenShellMenuAt(const QStringList& Paths, const QPoint& Global, const QModelIndex& Source)
{
    if (Paths.isEmpty()) return false;
    auto* Viewport = IsThumbnailMode() ? thumbnails_->listView()->viewport() : grid_->viewport();
    POINT Position{};
    if (!NativeScreenPoint(Viewport, Viewport->mapFromGlobal(Global), Position)) return false;
    auto At = Source;
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(At.model())) At = Proxy->mapToSource(At);
    return OpenShellContextMenuForObjects(Paths, Position.x, Position.y, reinterpret_cast<void*>(window()->winId()), shellExtras(Paths, At));
}

QStringList CGridView::DragPaths(const QModelIndex& Index) const
{
    auto Source = Index;
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (!model_ || !Source.isValid() || Source.model() != model_) return {};
    const auto Item = model_->GetFileInfo(Source);
    // Shell menus may fall back to the current directory; drags must never do so.
    if (!Item || Item->Name_ == "..") return {};
    if (Item->storageEntry_ && (hc::remote::panel::IsRemote(Item->storageEntry_->locator_)
        || Item->storageEntry_->locator_.root_.starts_with("git://"))) {
        const auto* Native = qobject_cast<CFSModel*>(model_);
        if (!Native || !Native->CanUseSnapshot() || Native->WorkspaceLocation().kind_ != hc::storage::LocatorKind::Plugin) return {};
        QStringList Paths;
        for (const auto& At : IsSourceSelected(Source) ? SelectedSourceIndexes() : QModelIndexList{Source}) {
            auto Selected = model_->GetFileInfo(At);
            if (!Selected || Selected->Name_ == ".." || !Selected->storageEntry_) return {};
            Paths.append(hc::remote::panel::StoredPath(Selected->storageEntry_->locator_));
        }
        return Paths;
    }
    return ShellMenuPaths(Source, IsSourceSelected(Source));
}

QString CGridView::FileDropDirectory(const QModelIndex& Index, bool SameView) const
{
    const auto* Native = qobject_cast<CFSModel*>(model_);
    if (!Native || !Native->CanUseSnapshot() || IsEditing()) return {};
    const auto Kind = Native->WorkspaceLocation().kind_;
    const bool Remote = Kind == hc::storage::LocatorKind::Plugin && hc::remote::panel::IsRemote(Native->WorkspaceLocation())
        && Native->GetRoot() && Native->GetRoot()->WriteProvider();
    auto Source = Index;
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (Kind == hc::storage::LocatorKind::Archive) {
        const auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Bridge || !Bridge->PackBlocked(Native).isEmpty() || (Source.isValid() && Source.model() != model_)) return {};
        auto At = Native->WorkspaceLocation();
        const auto Item = Source.isValid() ? model_->GetFileInfo(Source) : nsHC::TySpFileSource{};
        if (!Item || !(Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) return SameView ? QString{} : QString::fromStdString(Serialize(At));
        if (Item->Name_ != "..") return Item->storageEntry_ ? QString::fromStdString(Serialize(Item->storageEntry_->locator_)) : QString{};
        // 맨 위의 '..'은 압축 파일이 있는 폴더다. 압축 속 압축에서는 바깥 압축 파일이라 받지 않는다.
        auto& Entry = At.nesting_.back().entry_;
        while (Entry.size() > 1 && Entry.ends_with('/')) Entry.pop_back();
        if (Entry == "/") {
            if (At.nesting_.size() != 1) return {};
            return hc::remote::panel::IsPeer(At) ? hc::remote::panel::Path(hc::remote::panel::Outside(At)) : QFileInfo(DropContainer(At)).absolutePath();
        }
        const auto Cut = Entry.rfind('/');
        Entry = Cut == std::string::npos || Cut == 0 ? "/" : Entry.substr(0, Cut);
        return QString::fromStdString(Serialize(At));
    }
    if (!Remote && !Native->IsSearchResults() && Kind != hc::storage::LocatorKind::Local && Kind != hc::storage::LocatorKind::Smb) return {};
    if (Source.isValid()) {
        if (Source.model() != model_) return {};
        const auto Item = model_->GetFileInfo(Source);
        if (Remote && Item && (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY)) {
            if (Item->Name_ == "..") {
                const auto Parent = hc::remote::panel::Up(Native->WorkspaceLocation());
                return Parent ? hc::remote::panel::Path(*Parent) : QString{};
            }
            return Item->storageEntry_ ? hc::remote::panel::Path(Item->storageEntry_->locator_) : QString{};
        }
        if (Item && (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY))
            return QDir::cleanPath(QDir::fromNativeSeparators(Native->GetFileFullPath(Source)));
        // 평면 보기: 파일 위에 놓으면 그 파일이 있는 폴더다.
        if (Item && Item->storageEntry_ && Native->IsFlatListing())
            return QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(QString::fromStdString(Item->storageEntry_->locator_.root_))).absolutePath());
    }
    // 평면 보기의 빈 곳은 기준 폴더다. Everything 결과는 목적지가 없다.
    if (!SameView && Native->IsFlatListing()) return QDir::cleanPath(QDir::fromNativeSeparators(Native->FlatBase()));
    // Search results have no background destination; same-view drops require a folder.
    if (SameView || Native->IsSearchResults()) return {};
    if (Remote) return hc::remote::panel::Path(Native->WorkspaceLocation());
    return QDir::cleanPath(QDir::fromNativeSeparators(Native->GetCurrentPathWithRoot()));
}

Qt::DropAction CGridView::ChooseFileDropAction(int Count, const QString& Destination, Qt::DropActions Allowed, const QPoint& Position)
{
    QMenu Menu(this); Menu.setObjectName("hc.fileDropMenu");
    auto* Header = new QWidget(&Menu);
    auto* Layout = new QVBoxLayout(Header); Layout->setContentsMargins(28, 8, 16, 8); Layout->setSpacing(4);
    auto* CountLabel = new QLabel(tr("%1개 항목").arg(Count), Header);
    auto* TargetLabel = new QLabel(Header); TargetLabel->setObjectName("hc.fileDropDestination");
    const auto Target = DropText(Destination);
    // Bound long UNC paths without hiding their full value from hover/assistive tools.
    const auto Available = screen() ? screen()->availableGeometry().width() : 800;
    TargetLabel->setText(TargetLabel->fontMetrics().elidedText(tr("대상  %1").arg(Target), Qt::ElideMiddle, qMin(440, Available - 100)));
    TargetLabel->setToolTip(Target); TargetLabel->setAccessibleName(tr("대상  %1").arg(Target));
    auto Palette = TargetLabel->palette(); Palette.setColor(QPalette::WindowText, recordColors_[fm::style::Token::Fg3]); TargetLabel->setPalette(Palette);
    Layout->addWidget(CountLabel); Layout->addWidget(TargetLabel);
    auto* HeaderAction = new QWidgetAction(&Menu); HeaderAction->setDefaultWidget(Header); Menu.addAction(HeaderAction);
    Menu.addSeparator();
    const auto Add = [&](const QString& Text, fm::style::Glyph Glyph, Qt::DropAction Action) {
        auto* Item = Menu.addAction(fm::style::themedGlyphIcon(Glyph, &Menu), Text);
        Item->setData(int(Action)); Item->setEnabled(Allowed.testFlag(Action)); return Item;
    };
    auto* Copy = Add(tr("여기에 복사"), fm::style::Glyph::Copy, Qt::CopyAction);
    Add(tr("여기로 이동"), fm::style::Glyph::Move, Qt::MoveAction);
    Add(tr("여기에 바로 가기 만들기"), fm::style::Glyph::ReturnArrow, Qt::LinkAction);
    Menu.addSeparator(); auto* Cancel = Menu.addAction(tr("취소")); Cancel->setData(int(Qt::IgnoreAction));
    Menu.setDefaultAction(Copy); Menu.setActiveAction(Copy->isEnabled() ? Copy : Cancel);
    const auto* Chosen = Menu.exec(Position);
    return Chosen && Chosen->data().isValid() ? Qt::DropAction(Chosen->data().toInt()) : Qt::IgnoreAction;
}

void CGridView::HandleFileDrag(QEvent* Event, QWidget* Watched, bool Background, bool OtherTab, const QString& Folder)
{
    if (Event->type() == QEvent::DragLeave) { rightDrop_ = false; Event->accept(); return; }
    auto* Drop = static_cast<QDropEvent*>(Event);
    if (Event->type() == QEvent::DragEnter) rightDrop_ = false;
    rightDrop_ |= Drop->buttons().testFlag(Qt::RightButton)
        || Drop->mimeData()->data("application/x-hypercommander-drag-button") == "right";
    if (rightDrop_) { suppressMouseContextMenu_ = true; rightPressActive_ = false; }
    QStringList Paths;
    for (const auto& Url : Drop->mimeData()->urls()) {
        if (!Url.isLocalFile() || Url.toLocalFile().contains(QChar::Null) || !QDir::isAbsolutePath(Url.toLocalFile())) { Drop->ignore(); return; }
        Paths.append(QDir::cleanPath(QDir::fromNativeSeparators(Url.toLocalFile())));
    }
    Paths.removeDuplicates();
    const bool Internal = activeRemoteDrag && Drop->mimeData()->data("application/x-hypercommander-remote") == activeRemoteDrag->token_;
    if (Internal) Paths = activeRemoteDrag->paths_;
    auto Allowed = Drop->possibleActions() & (Qt::CopyAction | Qt::MoveAction | Qt::LinkAction);
    const auto Offered = Allowed;
    const bool FromBin = !Paths.isEmpty() && std::all_of(Paths.begin(), Paths.end(), [](const auto& Path) { return hc::recycle::Locate(Path).kind_ == hc::recycle::Place::Kind::Item; });
    const bool KeepSource = Drop->modifiers().testFlag(Qt::ControlModifier);
    // 휴지통에서 꺼내는 끌기는 이동이 기본이고 Ctrl 을 누르면 복사다. 그 밖의 왼쪽 끌기는 언제나 복사한다.
    if (!rightDrop_) Allowed &= FromBin && !KeepSource && Allowed.testFlag(Qt::MoveAction) ? Qt::MoveAction : Qt::CopyAction;
    const auto Reject = [&] {
        Drop->setDropAction(Qt::IgnoreAction);
        // Keep a valid payload's entry accepted so later DragMove events
        // can reach folders, while reporting a forbidden cursor here.
        if (Event->type() == QEvent::DragEnter && !Paths.isEmpty() && Allowed) Drop->accept();
        else Drop->ignore();
    };
    QModelIndex Index;
    if (Background) {
        // 목록 밖(단독 모드의 숨은 패널 단추)에 놓으면 이 목록의 폴더다.
    } else if (thumbnails_ && (Watched == thumbnails_->listView()->viewport() || Watched == thumbnails_->listView())) {
        const auto Point = thumbnails_->listView()->viewport()->mapFrom(Watched, Drop->position().toPoint());
        const auto Tile = thumbnails_->listView()->indexAt(Point);
        if (Tile.isValid()) Index = thumbnailModel_->SourceIndex(Tile.row());
    } else {
        const auto Point = grid_->viewport()->mapFrom(Watched, Drop->position().toPoint());
        const auto Hit = grid_->hitInfo(Point);
        if (Hit.info() == Qtitan::GridHitInfo::Cell) Index = Hit.modelIndex();
        else if (Hit.info() != Qtitan::GridHitInfo::Rows) { Reject(); return; }
    }
    const auto* Source = qobject_cast<const CGridView*>(Drop->source());
    const auto SourcePanel = Drop->mimeData()->data("application/x-hypercommander-source-panel");
    // 같은 패널이라도 다른 탭의 폴더에는 놓을 수 있다. 끄는 도중 탭이 바뀌면 끌어온 목록은 이 목록이 아니다.
    const bool SamePanel = !OtherTab && (Source ? Source == this : !SourcePanel.isEmpty() && SourcePanel == FilePanelDragToken(this).toUtf8());
    // 휴지통은 이동만 받는다. HC 에서 끈 파일은 놓은 뒤 확인을 받고 보낸다.
    auto* Listing = qobject_cast<CFSModel*>(model_);
    if (const auto Bin = Folder.isEmpty() ? hc::recycle::ViewOf(Listing) : hc::recycle::PanelView{}) {
        const bool Internal = !SourcePanel.isEmpty() || Source;
        const bool Takes = Bin.kind_ == hc::recycle::PanelView::Kind::Drive || Bin.kind_ == hc::recycle::PanelView::Kind::Everywhere;
        if (!Takes || SamePanel || FromBin || KeepSource || Paths.isEmpty() || !(Internal || Offered.testFlag(Qt::MoveAction))) { Reject(); return; }
        if (Event->type() == QEvent::Drop) {
            rightDrop_ = false;
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            if (!Bridge || !Bridge->RunFrom(this, [&](CommandWindow*) { Bridge->DropToBin(Paths, Listing); })) {
                Drop->ignore(); return;
            }
        }
        // 원본을 지우는 일은 HC 의 작업이 한다. 끌어온 프로그램이 다시 지우면 안 된다.
        Drop->setDropAction(!Offered.testFlag(Qt::MoveAction) ? Qt::CopyAction : Event->type() == QEvent::Drop ? Qt::TargetMoveAction : Qt::MoveAction);
        Drop->accept(); return;
    }
    const auto Destination = Folder.isEmpty() ? FileDropDirectory(Index, SamePanel) : Folder;
    const auto Inside = DropInside(Destination);
    if (Internal || Inside || hc::remote::panel::IsRemote(Destination)) Allowed.setFlag(Qt::LinkAction, false);
    const auto Place = Inside ? DropContainer(*Inside) : Destination;
    const bool Recursive = std::any_of(Paths.begin(), Paths.end(), [&](const auto& Path) { return hc::remote::panel::Holds(Path, Place); });
    if (Paths.isEmpty() || Destination.isEmpty() || Recursive || !Allowed) { Reject(); return; }
    auto Action = Allowed.testFlag(Qt::CopyAction) ? Qt::CopyAction : Allowed.testFlag(Qt::MoveAction) ? Qt::MoveAction : Qt::LinkAction;
    if (Event->type() == QEvent::Drop) {
        const bool Right = std::exchange(rightDrop_, false);
        QPointer<CGridView> Alive(this);
        if (Right) Action = ChooseFileDropAction(Paths.size(), Destination, Allowed, Watched->mapToGlobal(Drop->position().toPoint()));
        if (!Alive || Action == Qt::IgnoreAction) { Drop->ignore(); return; }
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        if (!Bridge || !Bridge->RunFrom(this, [&](CommandWindow*) {
            const bool Own = activeRemoteDrag && Drop->mimeData()->data("application/x-hypercommander-origin") == activeRemoteDrag->token_;
            Bridge->DropFiles(Paths, Destination, Action, Internal ? activeRemoteDrag->sources_ : std::vector<hc::operations::OperationSource>{},
                Own ? activeRemoteDrag->removeSelection_ : std::function<void()>{});
        })) { Drop->ignore(); return; }
        // HC owns source removal in its asynchronous move job. The source
        // application must not delete it again when the OLE loop returns.
        if (Action == Qt::MoveAction) Action = Qt::TargetMoveAction;
    }
    Drop->setDropAction(Action); Drop->accept(); return;
}

QStringList CGridView::ShellMenuPaths(const QModelIndex& Index, bool UseSelection) const
{
    const auto* Native = qobject_cast<CFSModel*>(model_);
    if (!Native || !Native->CanUseSnapshot() || !view_) return {};
    const auto Kind = Native->WorkspaceLocation().kind_;
    if (!Native->IsSearchResults() && !Native->IsRecycleView() && Kind != hc::storage::LocatorKind::Local && Kind != hc::storage::LocatorKind::Smb) return {};
    const auto SourceIndex = [](QModelIndex At) {
        while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(At.model())) At = Proxy->mapToSource(At);
        return At;
    };
    QStringList Paths;
    const auto Append = [&](const QModelIndex& At) {
        const auto Source = SourceIndex(At);
        if (!Source.isValid() || Source.model() != model_) return;
        const auto Item = model_->GetFileInfo(Source);
        if (Item && Item->Name_ != "..") Paths.append(Native->GetFileFullPath(Source));
    };
    if (UseSelection)
        for (const auto& Source : SelectedSourceIndexes()) Append(Source);
    if (Paths.isEmpty()) Append(Index.isValid() ? Index : retrieveCursorIndex());
    if (Paths.isEmpty()) Paths.append(model_->GetCurrentPathWithRoot());
    for (auto& Path : Paths) Path = QDir::fromNativeSeparators(Path);
    Paths.removeDuplicates();
    return Paths;
}

bool CGridView::ShowShellMenu(const QModelIndex& Index, bool AtCursor)
{
    if (IsEditing()) return false;
    if (IsGroupFocused() && !Index.isValid() && CaptureSelection().isEmpty()) return false;
    auto Source = Index.isValid() ? Index : retrieveCursorIndex();
    while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
    if (Source.isValid() && Source.model() != model_) return false;
    const auto Visible = proxy_ ? proxy_->mapFromSource(Source) : Source;
    const auto Row = view_->getRow(Visible);
    const bool UseSelection = !AtCursor || (Index.isValid() && Row.isValid() && view_->modelController()->isRowSelected(Row));
    auto Paths = ShellMenuPaths(Source, UseSelection);
    if (Paths.isEmpty()) return false;
    if (AtCursor && !Index.isValid()) Paths = {model_->GetCurrentPathWithRoot()};
    POINT Position{};
    // Remote/input desktops can deny GetCursorPos even while the file panel
    // receives mouse events. Keep the menu usable at the focused row instead.
    if (!AtCursor || !GetCursorPos(&Position)) {
        QWidget* Viewport = nullptr;
        const auto Anchor = anchorInViewport(Row.isValid() ? Source : QModelIndex{}, Viewport);
        if (!NativeScreenPoint(Viewport, Anchor, Position)) return false;
    }
    viewClickTimer_.stop();
    return OpenShellContextMenuForObjects(Paths, Position.x, Position.y, reinterpret_cast<void*>(window()->winId()), shellExtras(Paths, Source));
}

Qtitan::GridViewBase* CGridView::BaseView() const
{
    return view_;
}

CFsModelT* CGridView::BaseModel() const
{
    return model_;
}

//////////////////////////////////////////////////////////////////////////////
///

void CGridView::oo_grid_contextMenu( Qtitan::ContextMenuEventArgs* Args )
{
    if (suppressMouseContextMenu_ || rightPressActive_) { Args->setHandled(true); return; }
    const auto Info = Args->hitInfo();
    const auto Type = Info.info();
    if (Type == GridHitInfo::Column || Type == GridHitInfo::GroupRow || Type == GridHitInfo::GroupBranchButton) { showGroupingMenu(Args); return; }
    if (Type != GridHitInfo::Cell && Type != GridHitInfo::Rows) return;
    // 오른쪽 클릭은 설정의 메뉴, Shift+오른쪽 클릭은 반대 메뉴(설계 261110 9.1절).
    const bool Shift = (contextGlobal_.isNull() ? QGuiApplication::keyboardModifiers() : contextModifiers_).testFlag(Qt::ShiftModifier);
    ShowContextMenu(Type == GridHitInfo::Cell ? Info.modelIndex() : QModelIndex{}, MenuOrigin::Mouse, RightClickOpensShellMenu() != Shift);
    Args->setHandled( true );
}

void CGridView::resetRenameClicks()
{
    viewClickTimer_.stop();
    mouseRenameIndex_ = QPersistentModelIndex{};
    lastNameClickIndex_ = QPersistentModelIndex{};
    lastNameClickTime_.invalidate();
}

void CGridView::oo_grid_cellClicked( Qtitan::CellClickEventArgs* Args )
{
    const auto& Cell = Args->cell();
    if (!panelActive_ || !plainLeftClick_ || Cell.modelIndex().column() != 0 || IsEditing()
        || !hc::settings::AppSettings().Read(hc::settings::Section::Options).toObject()["renameOnSlowClick"].toBool(hc::defaults::DefaultValue("options/renameOnSlowClick").toBool())) {
        lastNameClickIndex_ = QPersistentModelIndex{}; lastNameClickTime_.invalidate(); return;
    }
    const auto Index = Cell.modelIndex();
    const int Interval = QApplication::doubleClickInterval();
    const auto Elapsed = lastNameClickTime_.isValid() ? lastNameClickTime_.elapsed() : -1;
    // Selection alone never requests editing. Require two fresh name clicks,
    // slower than a double-click but within three double-click intervals.
    if (lastNameClickIndex_ == Index && Elapsed >= Interval && Elapsed <= 3 * Interval) {
        mouseRenameIndex_ = Index;
        viewClickTimer_.start(Interval);
    }
    lastNameClickIndex_ = Index; lastNameClickTime_.start();
}

void CGridView::oo_grid_rowDblClicked( Qtitan::RowClickEventArgs* Args )
{
    auto Row = Args->row();
    if (Row.isValid() && Row.type() == Qtitan::GridRow::GroupRow) { Row.setGroupExpanded(!Row.isGroupExpanded()); Args->setHandled(true); return; }
    const auto Index = Row.modelIndex( 0 );
    const auto StCommandMgr = TyStCommandMgr::GetInstance();

    if( view_->activeEditor() != nullptr )
        view_->closeEditor();

    resetRenameClicks();

    QKeyEvent Event( QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier );

    Args->setHandled( StCommandMgr->ProcessKeyPressEvent( this, &Event, Index ) );
}

void CGridView::oo_grid_rowFocusChanged( int OldRowIndex, int NewRowIndex )
{
    hc::startup::Span InputTrace("input.commander.focusChanged");
    if (OldRowIndex != NewRowIndex) { resetRenameClicks(); emit sigPreviewSelectionChanged(); }
    // Qtitan may report the row move after the destination editor has opened.
    if (renameEditor_ && !renameSubmitting_ && !renameAwaitingRefresh_ && renameResetKey_.isEmpty() && OldRowIndex != NewRowIndex) {
        const auto Editing = proxy_ ? proxy_->mapFromSource(renameIndex_) : QModelIndex(renameIndex_);
        if (!Editing.isValid() || retrieveCursorIndex() != Editing) CancelRename();
    }
    UNREFERENCED_PARAMETER( OldRowIndex );
    UNREFERENCED_PARAMETER( NewRowIndex );

    ////qDebug() << qMakePair( OldRowIndex, NewRowIndex );

    viewClickTimer_.stop();

    //for( const auto& State : vecTabStates )
    //    State->LastFocusedRowIndex = -1;
    //
    //retrieveFocusState()->LastFocusedRowIndex = OldRowIndex;
}

void CGridView::oo_grid_editorStarting( Qtitan::EditorEventArgs* Args )
{
    // Reject every native editor, including Enter with modifiers and explicit
    // showEditor calls. Only BeginRename may open the product rename editor.
    viewClickTimer_.stop(); mouseRenameIndex_ = QPersistentModelIndex{};
    Args->setHandled(true);
}

void CGridView::oo_grid_editorStarted( Qtitan::EditorEventArgs* Args )
{
    //if( Args->column()->index() != 0 )
    //    return;

    //const auto View = retrieveFocusView();
    //const auto Editor = View->activeEditor();
    //const auto LineEdit = qobject_cast< QLineEdit* >( Editor->getCellWidget() );

    //// 파일이름의 경우
    //LineEdit->setTextMargins( 2, 0, 2, 0 );
    //LineEdit->setObjectName( "edtFieldOnList" );
    //LineEdit->installEventFilter( this );
    //LineEdit->setStyleSheet( "margin-left: 28px;" );        // 파일 이름 옆에 나타나는 아이콘의 크기를 측정하여 지정해야한다. 

    //// 색상 설정
    //auto Pal = QGuiApplication::palette();
    //Pal.setColor( QPalette::Base, QColor( "black" ) );
    //Pal.setColor( QPalette::WindowText, QColor( "silver" ) );
    //Pal.setColor( QPalette::Text, QColor( "silver" ) );
    //LineEdit->setPalette( Pal );

    //auto Text = LineEdit->text();

    //if( Text.contains( '.' ) == true )
    //{
    //    LineEdit->setSelection( 0, static_cast< int >( Text.lastIndexOf( '.' ) ) );
    //}
    //else
    //{
    //    LineEdit->selectAll();
    //}
}

void CGridView::oo_grid_editorPosting( Qtitan::EditorEventArgs* Args )
{
    //if( Args->column()->index() != 0 )
    //    return;

    //const auto State = retrieveFocusState();
    //const auto View = State->View;
    //const auto Editor = View->activeEditor();
    //const auto LineEdit = qobject_cast< QLineEdit* >( Editor->getCellWidget() );

    //const auto Ret = State->Model->Rename( State->ProxyModel->mapToSource( Args->row().modelIndex( 0 ) ), LineEdit->text() );

    //Args->setHandled( Ret == ERROR_SUCCESS );
}

void CGridView::oo_grid_selectionChanged( Qtitan::GridSelection* NewSelection, Qtitan::GridSelection* OldSelection )
{
    if (GroupingActive() && !groupingProjection_ && !groupInteractionPending_ && !groupingReset_ && !groupingUpdateDepth_) {
        const auto Before = groupedSelection_;
        QSet<QString> Old, Next;
        for (const auto& Index : OldSelection->selectedRowIndexes()) { const auto Key = sourceSelectionKey(Index); if (!Key.isEmpty()) Old.insert(Key); }
        for (const auto& Index : NewSelection->selectedRowIndexes()) { const auto Key = sourceSelectionKey(Index); if (!Key.isEmpty()) Next.insert(Key); }
        for (const auto& Key : Old) if (!Next.contains(Key)) groupedSelection_.remove(Key);
        groupedSelection_.unite(Next);
        if (Before != groupedSelection_) emit sigSelectionIdentityChanged();
    }
    if (model_) {
        model_->setProperty("hc.selectAllEntries", false);
        // Publish after legacy panel toggle bookkeeping and reset restoration.
        // One queued summary also covers select-all and command-driven marks.
        selectionSummaryTimer_.start(0);
    }
    UNREFERENCED_PARAMETER( NewSelection );
    UNREFERENCED_PARAMETER( OldSelection );

    viewClickTimer_.stop();

    //for( const auto& State : vecTabStates )
    //    State->LastFocusedRowIndex = -1;
}

void CGridView::syncViewportBackground()
{
    auto Palette = grid_->palette();
    Palette.setColor(QPalette::All, grid_->backgroundRole(), recordColors_[fm::style::Token::Surface]);
    grid_->setPalette(Palette);
    grid_->viewport()->setPalette(Palette);
    grid_->viewport()->setAutoFillBackground(true);
    grid_->viewport()->update();
}

void CGridView::positionColumnStatus()
{
    if (!columnStatus_) return;
    auto* Overlay = columnStatus_->parentWidget();
    const int Available = presentationStack_->width();
    const auto Size = Overlay->sizeHint();
    // A long message must still leave the leading headers available for re-sorting.
    // The full text is also exposed by the status label's tooltip.
    const int Width = qMin(Size.width(), Available / 2);
    Overlay->setGeometry(Available - Width, 0, Width, Size.height());
}

bool CGridView::middleClick( const QMouseEvent& Event, bool Tile )
{
    const auto At = Event.position().toPoint();
    QModelIndex Index;
    if (Tile) {
        const auto Item = thumbnails_->listView()->indexAt(At);
        if (Item.isValid()) Index = thumbnailModel_->SourceIndex(Item.row());
    } else if (const auto Hit = grid_->hitInfo(At); Hit.info() == Qtitan::GridHitInfo::Cell) Index = Hit.modelIndex();
    if (Event.type() != QEvent::MouseButtonRelease) {
        auto Source = Index;
        while (const auto* Proxy = qobject_cast<const QAbstractProxyModel*>(Source.model())) Source = Proxy->mapToSource(Source);
        const auto Item = Source.isValid() && Source.model() == model_ ? model_->GetFileInfo(Source) : nsHC::TySpFileSource{};
        middlePress_ = Item && (Item->Attributes_ & FILE_ATTRIBUTE_DIRECTORY) ? QPersistentModelIndex(Index) : QPersistentModelIndex{};
        return middlePress_.isValid();
    }
    const auto Pressed = std::exchange(middlePress_, {});
    if (!Pressed.isValid()) return false;
    if (Index == QModelIndex(Pressed))
        if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge()) Bridge->ExecuteFrom(this, "hc.tab.openFolder", Index);
    return true;
}

bool CGridView::eventFilter( QObject* Watched, QEvent* Event )
{
    if (Watched == presentationStack_ && Event->type() == QEvent::Resize) positionColumnStatus();
    if (forwardingSelectionNavigation_) return false;
    if(hc::startup::Enabled()&&Event->type()==QEvent::KeyPress){
        const auto* Key=static_cast<QKeyEvent*>(Event);
        if(hc::startup::Data().ready_&&!startupInput_&&(Key->key()==Qt::Key_Down||Key->key()==Qt::Key_Up)){
            startupInput_=true;startupInputFocus_=CaptureFocus();hc::startup::Record("input.received",{{"key",Key->key()},{"focus",startupInputFocus_}});
        }
    }
    const bool GridViewport = Watched == grid_->viewport();
    if (!ruleGaps_.isEmpty()) {
        if (GridViewport && (Event->type()==QEvent::Paint || Event->type()==QEvent::Resize)) positionRuleTargets();
        if (GridViewport && (Event->type()==QEvent::MouseButtonPress || Event->type()==QEvent::MouseButtonDblClick ||
            Event->type()==QEvent::DragMove || Event->type()==QEvent::Drop || Event->type()==QEvent::ContextMenu)) {
            const auto Point=Event->type()==QEvent::DragMove || Event->type()==QEvent::Drop ?
                static_cast<QDropEvent*>(Event)->position().toPoint() : Event->type()==QEvent::ContextMenu ?
                static_cast<QContextMenuEvent*>(Event)->pos() : static_cast<QMouseEvent*>(Event)->position().toPoint();
            for (const auto& Gap : std::as_const(ruleGaps_)) if (Gap.layer_->isVisible() && Gap.layer_->geometry().contains(Point)) {
                Event->ignore();
                return true;
            }
        }
        if (!GridViewport && Event->type()==QEvent::Paint && Watched->objectName()=="hc.rule.targets") {
            auto* Layer=static_cast<QWidget*>(Watched);
            const auto It=ruleGaps_.constFind(Layer->property("hc.anchor").toInt());
            if (It==ruleGaps_.cend() || It->rows_.isEmpty()) return true;
            QPainter Painter(Layer);
            const int H=It->height_/int(It->rows_.size()), W=Layer->width();
            const auto Color=Layer->palette().base().color().lightness()<128 ? QColor("#c5a1ff") : QColor("#7548b4");
            const int Date=Painter.fontMetrics().horizontalAdvance(tr("정리 미리보기"))+16;
            const int Size=Painter.fontMetrics().horizontalAdvance("+5000")+14;
            int CountRight=W-Date;
            QMap<int,int> Widths;
            // In a two-line record the full-width name occupies its own band.
            for (int Index=IsTwoLine()?1:0; Index<model_->columnCount(); ++Index) {
                const auto* C=static_cast<Qtitan::GridTableColumn*>(view_->getColumnByModelColumn(Index));
                if (C && C->isVisible()) Widths.insert(C->visualIndex(),C->width());
            }
            if (Widths.size()>=3) {
                const auto Edge=Widths.first()+std::next(Widths.cbegin()).value()-view_->horizontalScrollBar()->value();
                if (Edge>Size+30 && Edge<W-Date) CountRight=Edge;
            }
            int Y=-Layer->property("hc.offset").toInt();
            for (const auto& Row : It->rows_) {
                Painter.setPen(QPen(Color,1,Qt::DashLine));
                Painter.drawLine(0,Y,W,Y);
                Painter.drawLine(0,Y+H-1,W,Y+H-1);
                Painter.setPen(Color);
                const int Width=qMax(10,CountRight-Size-12);
                Painter.drawText(QRect(6,Y,Width,H),Qt::AlignVCenter|Qt::AlignLeft,
                    Painter.fontMetrics().elidedText("↳ "+Row.first,Qt::ElideMiddle,Width));
                Painter.drawText(QRect(CountRight-Size,Y,Size-6,H),Qt::AlignVCenter|Qt::AlignRight,"+"+QString::number(Row.second));
                Painter.drawText(QRect(CountRight+6,Y,Date,H),Qt::AlignVCenter|Qt::AlignLeft,tr("정리 미리보기"));
                Y+=H;
            }
            return true;
        }
    }

    if (GridViewport && Event->type() == QEvent::ToolTip) {
        auto* Help = static_cast<QHelpEvent*>(Event);
        const auto Hit = grid_->hitInfo(Help->pos());
        const auto* Model = qobject_cast<CFSModel*>(model_);
        if (Model && Model->NetworkSortPartial() && Hit.info() == Qtitan::GridHitInfo::Column && Hit.columnIndex() >= 0) {
            const auto Id = QUuid(columnAdapter_->ColumnId(Hit.columnIndex()));
            for (const auto& Sort : Model->ColumnSorts()) if (Sort.columnId_ == Id) {
                QToolTip::showText(Help->globalPos(), columnStatusText_, grid_->viewport(), Hit.rect());
                return true;
            }
        }
    }
    const bool TileViewport = thumbnails_ && Watched == thumbnails_->listView()->viewport();
    const bool FileSurface = GridViewport || TileViewport || Watched == grid_ || (thumbnails_ && Watched == thumbnails_->listView());
    if (FileSurface && Event->type() == QEvent::ContextMenu) {
        const auto* Context = static_cast<QContextMenuEvent*>(Event);
        if (Context->reason() == QContextMenuEvent::Keyboard) {
            suppressMouseContextMenu_ = false; Event->accept();
            // 메뉴 키 · Shift+F10이 hc.file.contextMenu 로 메뉴를 연 직후 같은 키가 만든 이벤트는 삼킨다.
            // 키를 해제한 사용자는 이 이벤트로 설정의 메뉴를 커서 행 아래에 연다(9.1절).
            if (keyboardMenuClosed_.isValid() && keyboardMenuClosed_.elapsed() < 500) return true;
            ShowContextMenu({}, MenuOrigin::Keyboard, RightClickOpensShellMenu());
            return true;
        }
        if (suppressMouseContextMenu_ || rightPressActive_) { Event->accept(); return true; }
        contextGlobal_ = Context->globalPos(); contextModifiers_ = Context->modifiers();
    }
    if (FileSurface && Event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape && rightPressActive_) {
        rightPressActive_ = false; suppressMouseContextMenu_ = true; dragPaths_.clear();
    }
    // 폴더를 가운데 단추로 누르면 새 탭에서 연다. 커서와 선택은 그대로 둔다.
    if ((GridViewport || TileViewport) && !IsEditing()
        && (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::MouseButtonDblClick || Event->type() == QEvent::MouseButtonRelease)
        && static_cast<QMouseEvent*>(Event)->button() == Qt::MiddleButton && middleClick(*static_cast<QMouseEvent*>(Event), TileViewport)) {
        Event->accept();
        return true;
    }
    if (GridViewport || TileViewport) {
        if (Event->type() == QEvent::MouseButtonPress) {
            dragPaths_.clear();
            const auto* Mouse = static_cast<QMouseEvent*>(Event);
            dragButton_ = Mouse->button();
            if (dragButton_ == Qt::RightButton) {
                rightPressGlobalPosition_ = Mouse->globalPosition();
                rightPressActive_ = true; suppressMouseContextMenu_ = false;
            }
            if ((dragButton_ == Qt::LeftButton || dragButton_ == Qt::RightButton) && !IsEditing()) {
                dragPressPosition_ = Mouse->position().toPoint();
                QModelIndex Index;
                if (TileViewport) {
                    const auto Tile = thumbnails_->listView()->indexAt(dragPressPosition_);
                    if (Tile.isValid()) Index = thumbnailModel_->SourceIndex(Tile.row());
                } else {
                    const auto Hit = grid_->hitInfo(dragPressPosition_);
                    if (Hit.info() == Qtitan::GridHitInfo::Cell) Index = Hit.modelIndex();
                }
                dragPaths_ = DragPaths(Index);
            }
        } else if (Event->type() == QEvent::MouseButtonRelease || Event->type() == QEvent::MouseButtonDblClick) {
            dragPaths_.clear();
            const auto* Mouse = static_cast<QMouseEvent*>(Event);
            if (Mouse->button() == Qt::RightButton && rightPressActive_) {
                suppressMouseContextMenu_ |= Mouse->globalPosition() != rightPressGlobalPosition_;
                rightPressActive_ = false;
            }
        } else if (Event->type() == QEvent::MouseMove) {
            const auto* Mouse = static_cast<QMouseEvent*>(Event);
            if (rightPressActive_ && Mouse->buttons().testFlag(Qt::RightButton))
                suppressMouseContextMenu_ |= Mouse->globalPosition() != rightPressGlobalPosition_;
            if (!Mouse->buttons().testFlag(dragButton_)) dragPaths_.clear();
            else if (!dragPaths_.isEmpty() && (Mouse->position().toPoint() - dragPressPosition_).manhattanLength() >= QApplication::startDragDistance()) {
                const auto Paths = std::exchange(dragPaths_, {});
                const auto Button = dragButton_;
                suppressMouseContextMenu_ = true; rightPressActive_ = false;
                plainLeftClick_ = false; resetRenameClicks();
                // End the view's pressed state before entering the native OLE drag loop.
                QMouseEvent Release(QEvent::MouseButtonRelease, Mouse->position(), Mouse->globalPosition(),
                    Button, Qt::NoButton, Mouse->modifiers());
                QCoreApplication::sendEvent(Watched, &Release);
                resetRenameClicks();
                RemoteDrag Data;
                // 원격 연결을 만들지 않고 같은 프로세스 안에서 읽기 공급자만 넘긴다.
                const bool Git = Paths.front().startsWith("git://");
                const bool Remote = Git || hc::remote::panel::IsRemote(Paths.front());
                if (Remote) {
                    auto* Native = qobject_cast<CFSModel*>(model_);
                    if (!Native || !Native->CanUseSnapshot() || !Native->GetRoot()) return true;
                    QSet<QString> Wanted(Paths.begin(), Paths.end());
                    for (int Row = 0; Row < Native->rowCount() && !Wanted.isEmpty(); ++Row) {
                        const auto File = Native->GetFileInfo(Native->index(Row, 0));
                        if (!File || File->Name_ == ".." || !File->storageEntry_) continue;
                        const auto& Entry = *File->storageEntry_;
                        if (!Wanted.remove(hc::remote::panel::StoredPath(Entry.locator_))) continue;
                        Data.sources_.push_back({Entry, Native->ProviderFor(Entry), Native->GetRoot()->WriteProvider()});
                    }
                    if (!Wanted.isEmpty() || Data.sources_.size() != size_t(Paths.size())) return true;
                    Data.paths_ = Paths;
                    Data.token_ = QUuid::createUuid().toByteArray();
                }
                if (Data.token_.isEmpty()) Data.token_ = QUuid::createUuid().toByteArray();
                if (auto* Bridge = TyStCommandMgr::GetInstance()->Bridge())
                    Bridge->RunFrom(this, [&](CommandWindow*) { Data.removeSelection_ = Bridge->DragSelection(this, Paths); });
                QScopedValueRollback<RemoteDrag*> Active(activeRemoteDrag, &Data);
                QMimeData* Mime = nullptr;
                // 휴지통에서 끌면 원래 이름으로 꺼낸다. 이때만 이동도 허용한다.
                const auto* Listing = qobject_cast<CFSModel*>(model_);
                const bool FromBin = !Remote && Listing && Listing->IsRecycleView();
                if (Remote) {
                    Mime = new QMimeData;
                    Mime->setData("application/x-hypercommander-remote", Data.token_);
                } else {
                    auto* Files = new hc::ui::FileDragMime(Paths);
                    if (FromBin) Files->SetNameMap(hc::recycle::FileNameMap(Paths));
                    Mime = Files;
                }
                auto* Drag = new QDrag(this); Drag->setMimeData(Mime);
                Mime->setData("application/x-hypercommander-origin", Data.token_);
                Mime->setData("application/x-hypercommander-drag-button", Button == Qt::RightButton ? "right" : "left");
                Mime->setData("application/x-hypercommander-source-panel", FilePanelDragToken(this).toUtf8());
                // Explorer must copy a left drag even on the same volume.
                if (Git) Drag->exec(Qt::CopyAction, Qt::CopyAction);
                else if (FromBin) Drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
                else Drag->exec(Button == Qt::RightButton ? Qt::CopyAction | Qt::MoveAction | Qt::LinkAction : Qt::CopyAction, Qt::CopyAction);
                Drag->deleteLater();
                // 탐색기가 옮겨 간 항목의 기록을 지운다. 그대로 있는 항목은 건드리지 않는다.
                // 탐색기는 놓은 뒤에 따로 옮기므로 끌기가 끝난 시점에는 아직 남아 있을 수 있다.
                if (FromBin) for (const int Delay : {0, 3000, 20000})
                    QTimer::singleShot(Delay, qApp, [Paths] { (void)QtConcurrent::run([Paths] { hc::recycle::ForgetTaken(Paths); }); });
                // The shell target performs a move; never remove source files here.
                return true;
            }
        }
    }
    if (Event->type() == QEvent::ShortcutOverride && !IsEditing()
        && (Watched == grid_ || Watched == grid_->viewport())) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        const auto Id = hc::ui::ShortcutCommand(*Key, TyStCommandMgr::GetInstance()->Retrieve());
        const auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        const auto* Flat = qobject_cast<const CFSModel*>(model_);
        if (Id == "hc.navigate.enterFile" || Id.startsWith("hc.clipboard.")
            || (Key->key() == Qt::Key_Escape && Key->modifiers() == Qt::NoModifier && Bridge
                && (Bridge->HasFileClipboard() || Bridge->HasAudioPreview() || (Flat && Flat->IsFlatRunning())))
            || (Key->key() == Qt::Key_Backspace && Key->modifiers() == Qt::NoModifier && flatPresentation_)) {
            Event->accept(); return true;
        }
    }
    if (Event->type() == QEvent::KeyRelease && FileSurface) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if (!Key->isAutoRepeat() && Key->key() == selectionHeldKey_) finishSelectionInput();
    }
    if (Event->type() == QEvent::KeyPress && FileSurface && !IsEditing()) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        const auto Modifiers = Key->modifiers() & ~Qt::KeypadModifier;
        if (Modifiers == Qt::NoModifier && (Key->key() == Qt::Key_Up || Key->key() == Qt::Key_Down)) {
            if (const auto* Native = qobject_cast<CFSModel*>(model_); Native && !Native->CanUseSnapshot()) {
                // Repeats on the old snapshot coalesce into one move in the destination.
                pendingNavigationKey_ = Key->key();
                navigationKeyGeneration_ = Native->DirectoryGeneration();
                Event->accept();
                return true;
            }
            pendingNavigationKey_ = 0;
        }
        const bool ShiftNavigation = hc::ui::FileRowSelection::NavigationKey(Key->keyCombination());
        if (ShiftNavigation || hc::ui::CommandId(TyStCommandMgr::GetInstance()->Retrieve().value(Key->keyCombination())) == "hc.selection.invert") {
            Event->accept(); resetRenameClicks();
            // 선택 반전도 커서를 다음 항목으로 옮긴다. 방향키처럼 그동안 평면 · 검색 결과와 순위 반영을 미루게 알린다.
            hc::ui::InputGate::NoteNavigation();
            if (!Key->isAutoRepeat()) selectionHeldKey_ = Key->key();
            queueSelectionKey(Key->keyCombination()); return true;
        }
        // 평면 트리: → 펼치기, ← 접기(이미 접혔거나 파일이면 부모 폴더로).
        if (FlatTreeVisible() && Modifiers == Qt::NoModifier && flatTreeKey(Key->key())) { Event->accept(); return true; }
        // 평면 보기에서 Backspace는 상위 폴더 대신 평면 보기를 끝내고 기준 폴더로 돌아간다.
        if (flatPresentation_ && Key->key() == Qt::Key_Backspace && Modifiers == Qt::NoModifier) {
            Event->accept(); emit sigFlatExitRequested(); return true;
        }
    }
    if (Watched == grid_->viewport() && FlatTreeVisible()
        && (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::MouseButtonDblClick)
        && static_cast<QMouseEvent*>(Event)->button() == Qt::LeftButton
        && toggleFlatTreeAt(static_cast<QMouseEvent*>(Event)->position().toPoint())) { Event->accept(); return true; }
    if (Watched == grid_->viewport()
        && (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::MouseButtonDblClick)) {
        const auto* Mouse = static_cast<QMouseEvent*>(Event);
        viewClickTimer_.stop(); mouseRenameIndex_ = QPersistentModelIndex{};
        renamePressPosition_ = Mouse->position().toPoint();
        plainLeftClick_ = Event->type() == QEvent::MouseButtonPress
            && Mouse->button() == Qt::LeftButton && Mouse->modifiers() == Qt::NoModifier;
        const auto Hit = grid_->hitInfo(renamePressPosition_);
        if (!plainLeftClick_ || Hit.info() != Qtitan::GridHitInfo::Cell
            || Hit.modelIndex() != lastNameClickIndex_) resetRenameClicks();
        if (!IsEditing()) hc::ui::FileRowSelection(view_).Click(*Mouse, Hit,
            [this](int First, int Last, Qtitan::SelectionOperation Op) { selectVisibleFileRange(First, Last, Op); });
    }
    if (Watched == grid_->viewport() && Event->type() == QEvent::MouseMove && plainLeftClick_) {
        const auto* Mouse = static_cast<QMouseEvent*>(Event);
        if (Mouse->buttons().testFlag(Qt::LeftButton)
            && (Mouse->position().toPoint() - renamePressPosition_).manhattanLength() >= QApplication::startDragDistance()) {
            plainLeftClick_ = false; resetRenameClicks();
        }
    }
    if (renameEditor_ && Watched == renameEditor_) {
        if (Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride) {
            auto* Key = static_cast<QKeyEvent*>(Event);
            if ((renameSubmitting_ || renameAwaitingRefresh_) && renameDirection_ && Key->key() == Qt::Key_Home
                && (Key->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
                if (Event->type() == QEvent::KeyPress) renameHomePending_ = true;
                Event->accept();
                return true;
            }
            const bool RenameKey = hc::ui::CommandId(TyStCommandMgr::GetInstance()->Retrieve().value(Key->keyCombination())) == "hc.file.rename";
            if (!RenameKey && (Key->key() == Qt::Key_Left || Key->key() == Qt::Key_Right)
                && (Key->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier && renameEditor_->hasSelectedText()) {
                // 첫 화살표는 현재 캐럿 위치에서 선택만 풀고 이후 이동은 QLineEdit에 맡긴다.
                if (Event->type() == QEvent::KeyPress) renameEditor_->deselect();
                Event->accept();
                return true;
            }
            const bool MoveKey = !RenameKey && (Key->key() == Qt::Key_Up || Key->key() == Qt::Key_Down);
            const bool Special = RenameKey || Key->key() == Qt::Key_Escape || MoveKey
                || Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter;
            if (Special && Event->type() == QEvent::ShortcutOverride) { Event->accept(); return true; }
            if (Special) {
                // Each new editor must accept the held arrow key's repeat events.
                // Keep selection toggles and completion/cancellation single-shot.
                if (!Key->isAutoRepeat() || MoveKey) {
                    if (Key->key() == Qt::Key_Escape) { CancelRename(); EnsureKeyboardFocusOnView(); }
                    else if (RenameKey) { if (!renameSubmitting_ && !renameAwaitingRefresh_) selectRenameText(renameEditor_->selectedText() != renameEditor_->text()); }
                    else commitRename(Key->key() == Qt::Key_Up ? -1 : Key->key() == Qt::Key_Down ? 1 : 0);
                }
                return true;
            }
        }
    }
    if (Event->type() == QEvent::KeyPress && (Watched == grid_ || Watched == grid_->viewport()) && IsGroupFocused()) {
        const auto* Key = static_cast<QKeyEvent*>(Event);
        if ((Key->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier
            && (Key->key() == Qt::Key_Return || Key->key() == Qt::Key_Enter || Key->key() == Qt::Key_Left || Key->key() == Qt::Key_Right)) {
            auto Row = view_->focusedRow();
            Row.setGroupExpanded(Key->key() == Qt::Key_Right ? true : Key->key() == Qt::Key_Left ? false : !Row.isGroupExpanded());
            return true;
        }
    }
    if (FileSurface && (Event->type() == QEvent::DragLeave || Event->type() == QEvent::DragEnter || Event->type() == QEvent::DragMove || Event->type() == QEvent::Drop)) {
        HandleFileDrag(Event, static_cast<QWidget*>(Watched), false);
        return true;
    }
    if (Watched == grid_->viewport() && (Event->type() == QEvent::Paint || Event->type() == QEvent::Resize)) {
        if (Event->type() == QEvent::Resize) startupPaints_.clear();
        requestIconViewport();
    }
    // Changing the main window frame stylesheet on maximize repolishes children,
    // which resets viewport auto-fill. Restore it after stylesheet processing.
    if (Watched == grid_ && Event->type() == QEvent::StyleChange)
        QTimer::singleShot(0, this, &CGridView::syncViewportBackground);
    // A DPI change reloads icons at the new physical size.
    if (Event->type() == QEvent::FontChange || Event->type() == QEvent::Show || Event->type() == QEvent::DevicePixelRatioChange) requestPresentation();
    if (Watched == grid_->viewport() && Event->type() == QEvent::KeyPress) resetRenameClicks();

    if( Event->type() == QEvent::KeyPress )
    {
        resetRenameClicks();
        if( IsEditing() == true )
            return false;

        const auto KeyEvent = dynamic_cast< QKeyEvent* >( Event );
        const auto StCommandMgr = TyStCommandMgr::GetInstance();

        qDebug() << __FUNCTION__ << " : " << KeyEvent << KeyEvent->text();

        // 휴지통 목록에서만 Ctrl+R 은 복원이다. 다른 목록에서는 설정한 명령 그대로다.
        if (KeyEvent->key() == Qt::Key_R && KeyEvent->modifiers() == Qt::ControlModifier) {
            const auto* Listing = qobject_cast<CFSModel*>(model_); auto* Bridge = StCommandMgr->Bridge();
            if (Listing && Bridge && Listing->IsRecycleView()) { Bridge->ExecuteFrom(this, "hc.recycle.restore", retrieveCursorIndex()); return true; }
        }
        if( StCommandMgr->ProcessKeyPressEvent( this, KeyEvent, retrieveCursorIndex() ) == true )
            return true;
        // Configured commands take priority over the legacy Ctrl+A fallback.
        if (KeyEvent->matches(QKeySequence::SelectAll) && qobject_cast<CFSModel*>(model_)) {
            if (GroupingActive()) {
                QStringList Keys; for (const auto& Index : SelectionCandidates()) { const auto Key = sourceSelectionKey(Index); if (!Key.isEmpty()) Keys.append(Key); }
                RestoreSelection(Keys, CaptureFocus());
            } else view_->selectAll();
            model_->setProperty("hc.selectAllEntries", true);
            if (IsThumbnailMode()) emit sigThumbnailSelectionChanged();
            return true;
        }
    }

    if( Event->type() == QEvent::FocusOut )
    {
        if( Watched == grid_ || Watched == grid_->viewport() )
        {
            resetRenameClicks();
        }
    }

    return CViewT::eventFilter( Watched, Event );
}

void CGridView::resizeEvent( QResizeEvent* event )
{
    if (columnAdapter_) columnAdapter_->Request();
    requestPresentation();

    CViewT::resizeEvent( event );
}

bool CGridView::nativeEvent( const QByteArray& eventType, void* message, qintptr* result )
{
    int a = 0;
    if( eventType != "windows_generic_MSG" )
        return CViewT::nativeEvent( eventType, message, result );

    MSG* msg = static_cast< MSG* >( message );
    if( msg->message == WM_CHAR )
    {
        qDebug() << __FUNCTION__ << " : " << QChar( ushort( msg->wParam ) );
    }

    return false;
}

QModelIndex CGridView::retrieveCursorIndex() const
{
    if( view_ == nullptr )
        return {};

    const auto& Row = view_->focusedRow();
    if (!Row.isValid() || Row.type() != Qtitan::GridRow::DataRow) return {};

    return Row.modelIndex( 0 );
}

//////////////////////////////////////////////////////////////////////////////
///

constexpr auto WLX_PROC_ATOM = L"HyperCommander";

CInternalViewer::CInternalViewer( QWidget* Parent, Qt::WindowFlags f )
    : CViewBase( Parent, f )
{
}

CExternalViewer::CExternalViewer( QWidget* Parent, Qt::WindowFlags f )
    : CViewBase( Parent, f )
{
    // NOTE: 삭제 금지
    ( void )winId();
    atom = GlobalAddAtomW( WLX_PROC_ATOM );

    vbox_ = new QVBoxLayout;
    setLayout( vbox_ );
    vbox_->setContentsMargins( 0, 0, 0, 0 );
}

CExternalViewer::~CExternalViewer()
{
    if( viewer_ == nullptr )
        return;

    const auto Funcs = viewer_->Funcs();
    if( Funcs.ListCloseWindow != nullptr && hChild != nullptr )
        Funcs.ListCloseWindow( hChild );

    GlobalDeleteAtom( atom );
}

void CExternalViewer::SetWLX( TySpWLX Viewer )
{
    viewer_ = Viewer;
}

bool CExternalViewer::Initialize()
{
    bool IsInitialized = false;

    do
    {
        if( viewer_ == nullptr )
            break;

        setDefaultParams();

        wParent = new QWidget;
        hParent = reinterpret_cast< HWND >( wParent->winId() );

        hChild = ListLoad( hParent, GetFilePath(), 0 );
        if( hChild == nullptr )
            break;

        QWindow* Child_W = QWindow::fromWinId( reinterpret_cast< WId >( hChild ) );
        Child_W->setFlag( Qt::FramelessWindowHint );
        wChild = QWidget::createWindowContainer( Child_W, wParent, Qt::FramelessWindowHint );

        // Subclass viewer window to catch WM_COMMAND message.
        HWND Result = (HWND)SetWindowLongPtrW( hParent, GWLP_WNDPROC, ( LONG_PTR )cbWndProc );
        SetPropW( hParent, WLX_PROC_ATOM, Result );

        // Subclass plugin window to catch some hotkeys like 'n' or 'p'.
        Result = ( HWND )SetWindowLongPtrW( hChild, GWLP_WNDPROC, ( LONG_PTR )cbWndProcChild );
        SetPropW( hChild, WLX_PROC_ATOM, Result );

#if QT_VERSION_MAJOR == 5
        SetWindowLongPtrW( hChild, GWLP_HWNDPARENT, reinterpret_cast< LONG_PTR >( hParent ) );
#endif
        vbox_->addWidget( wChild );
        wChild->show();
        
        viewer_->SetWinId( hChild );

        IsInitialized = true;

    } while( false );

    return IsInitialized;
}

HWND CExternalViewer::ListLoad( HWND ParentWin, const QString& FilePath, int ShowFlags )
{
    if( viewer_ == nullptr )
        return {};

    const auto Funcs = viewer_->Funcs();
    if( Funcs.ListLoadW != nullptr )
        return Funcs.ListLoadW( hParent, const_cast< WCHAR* >( FilePath.toStdWString().c_str() ), 0 );

    if( Funcs.ListLoad != nullptr )
        Funcs.ListLoad( hParent, const_cast< CHAR* >( FilePath.toStdString().c_str() ), 0 );

    return {};
}

void CExternalViewer::setDefaultParams()
{
    const auto Funcs = viewer_->Funcs();
    if( Funcs.ListSetDefaultParams == nullptr )
        return;

    typedef struct
    {
        int size;
        DWORD PluginInterfaceVersionLow;
        DWORD PluginInterfaceVersionHi;
        char DefaultIniName[ MAX_PATH ];
    } ListDefaultParamStruct;

    ListDefaultParamStruct dps = { sizeof( ListDefaultParamStruct ), 2, 0 };

    const auto ini = QDir::toNativeSeparators( QCoreApplication::applicationDirPath() + "/lsplugins.ini" ).toLocal8Bit();
    strncpy_s( dps.DefaultIniName, ini.data(), ini.size() );

    Funcs.ListSetDefaultParams( &dps );
}

LRESULT CExternalViewer::cbWndProc( HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam )
{
    LRESULT Ret = 0;
    WNDPROC Prev = nullptr;
    if( uMsg == WM_LBUTTONDOWN )
    {
        int a = 0;
    }

    Prev = ( WNDPROC )GetPropW( hWnd, WLX_PROC_ATOM );
    if( Prev )
        Ret = CallWindowProcW( Prev, hWnd, uMsg, wParam, lParam );
    else
        Ret = DefWindowProcW( hWnd, uMsg, wParam, lParam );

    if( Ret == 0 && uMsg == WM_COMMAND && lParam != 0 )
    {
        const auto Window = QWindow::fromWinId( reinterpret_cast< WId >( hWnd ) );
        // Window->

        //    Lister:= TControl(GetLCLOwnerObject(hWnd));
        //    if Assigned(Lister) then Lister.Perform(Msg, wParam, lParam);
    }

    return Ret;

    //  if (Result = 0) and (Msg = WM_COMMAND) and (lParam <> 0) then
    //  begin
    //    Lister:= TControl(GetLCLOwnerObject(hWnd));
    //    if Assigned(Lister) then Lister.Perform(Msg, wParam, lParam);
    //  end;
    //end;
}

LRESULT CExternalViewer::cbWndProcChild( HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam )
{
    LRESULT Ret = 0;
    WNDPROC Prev = nullptr;
    if( uMsg == WM_LBUTTONDOWN )
    {
        int a = 0;
    }

    Prev = ( WNDPROC )GetPropW( hWnd, WLX_PROC_ATOM );
    if( Prev )
        Ret = CallWindowProcW( Prev, hWnd, uMsg, wParam, lParam );
    else
        Ret = DefWindowProcW( hWnd, uMsg, wParam, lParam );

    if( Ret == 0 && uMsg == WM_KEYDOWN )
        PostMessageW( GetParent( hWnd ), uMsg, wParam, lParam );

    return Ret;
}

//////////////////////////////////////////////////////////////////////////////
///

namespace {
class VideoPanelButton final : public QToolButton
{
public:
    enum Kind { Back, Follow, Close };
    VideoPanelButton(Kind Type, QAction* Action, QWidget* Parent) : QToolButton(Parent), kind_(Type)
    {
        setDefaultAction(Action);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setAccessibleName(Action->text());
    }

    void SetMode(bool Narrow, bool Entered)
    {
        narrow_ = Narrow;
        hint_ = !Narrow && Entered && kind_ == Back;
        const int Base = kind_ == Back ? 106 : kind_ == Follow ? 118 : 122;
        setFixedSize(Narrow ? 24 : qMax(Base, 42 + fontMetrics().horizontalAdvance(text())) + (hint_ ? 27 : 0), 24);
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        using fm::style::Token;
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter P(this);
        P.setRenderHint(QPainter::Antialiasing);
        if (kind_ == Follow || isDown() || underMouse()) {
            P.setPen(Qt::NoPen);
            P.setBrush(Colors[isDown() ? Token::Sel : kind_ == Follow ? Token::AccentSoft : Token::Alt]);
            P.drawRoundedRect(rect(), 6, 6);
        }
        const bool Filled = isDown() && Colors.fillsSelection();
        const auto Ink = Colors[!isEnabled() ? Token::Fg3 : Filled ? Token::OnAccent : Token::Fg];
        P.setPen(QPen(Ink, 1.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        P.setBrush(Qt::NoBrush);
        P.save();
        P.translate(narrow_ ? 4 : 9, 4);
        if (kind_ == Back) {
            P.drawRoundedRect(QRectF(1.5, 2.5, 13, 11), 1, 1);
            for (qreal Y : {5.5, 8., 10.5}) P.drawLine(QLineF(4, Y, Y == 10.5 ? 9 : 12, Y));
        } else if (kind_ == Follow) {
            QPainterPath Link;
            Link.moveTo(6.5, 9.5); Link.lineTo(9.5, 6.5);
            // SVG expands the 2.1 radius to half the diagonal between the endpoints.
            const qreal Radius = QLineF(3.5, 9, 6.5, 12).length() / 2;
            Link.moveTo(5, 7.5); Link.lineTo(3.5, 9);
            Link.arcTo(QRectF(5 - Radius, 10.5 - Radius, 2 * Radius, 2 * Radius), 135, 180);
            Link.lineTo(8, 10.5);
            Link.moveTo(11, 8.5); Link.lineTo(12.5, 7);
            Link.arcTo(QRectF(11 - Radius, 5.5 - Radius, 2 * Radius, 2 * Radius), -45, 180);
            Link.lineTo(8, 5.5);
            P.drawPath(Link);
        } else {
            // Keep both diagonals on the same device-pixel grid, including at 150%.
            const auto Transform = P.deviceTransform();
            const auto Dpr = Transform.m11();
            const int Side = qMax(2, qRound(8 * Dpr));
            const auto Corner = Transform.map(QPointF(4, 4)).toPoint();
            QImage Cross(Side, Side, QImage::Format_ARGB32_Premultiplied);
            for (int Y = 0; Y < Side; ++Y) {
                for (int X = 0; X < Side; ++X) {
                    const int Distance = qMin(qAbs(X - Y), qAbs(Side - 1 - X - Y));
                    const bool Endpoint = (X == 0 || X == Side - 1) && (Y == 0 || Y == Side - 1);
                    auto Pixel = Ink;
                    const qreal Coverage = Endpoint ? 0.5 : Distance == 0 ? 1.0
                        : qBound(0., (Dpr + 1) / 2 - Distance, 1.);
                    Pixel.setAlphaF(Ink.alphaF() * Coverage);
                    Cross.setPixelColor(X, Y, Pixel);
                }
            }
            Cross.setDevicePixelRatio(Dpr);
            P.drawImage(Transform.inverted().map(QPointF(Corner)), Cross);
        }
        P.restore();
        if (!narrow_) P.drawText(rect().adjusted(33, 0, -9, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
        if (hint_) {
            P.setPen(Colors[Filled ? Token::OnAccent : Token::Fg3]);
            P.drawText(rect().adjusted(0, 0, -9, 0), Qt::AlignVCenter | Qt::AlignRight, "Tab");
        }
    }
private:
    Kind kind_;
    bool narrow_ = false, hint_ = false;
};

class VideoPanelBar final : public QWidget
{
public:
    VideoPanelBar(QWidget* Parent, QAction* Back, QAction* Follow, QAction* Close) : QWidget(Parent)
    {
        setObjectName("hc.videoToolbar");
        setFixedHeight(32);
        hc::video::BindVideoFont(this, 12);
        auto* Row = new QHBoxLayout(this);
        Row->setContentsMargins(8, 4, 8, 4);
        Row->setSpacing(8);
        Row->addWidget(back_ = new VideoPanelButton(VideoPanelButton::Back, Back, this));
        Row->addWidget(follow_ = new VideoPanelButton(VideoPanelButton::Follow, Follow, this));
        Row->addWidget(title_ = new QLabel(this), 1);
        title_->setObjectName("hc.quickVideoTitle");
        title_->setTextFormat(Qt::PlainText);
        title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        Row->addWidget(close_ = new VideoPanelButton(VideoPanelButton::Close, Close, this));
    }

    void SetTitle(int Width, bool Entered, const QString& Name, const QString& Size)
    {
        const bool Narrow = Width <= 500;
        for (auto* Button : {back_, follow_, close_}) Button->SetMode(Narrow, Entered);
        const auto Caption = Narrow || Size.isEmpty() ? Name : Name + " · " + Size;
        const int Available = Width - back_->width() - follow_->width() - close_->width() - 40;
        auto Palette = title_->palette();
        Palette.setColor(QPalette::WindowText, fm::style::themeColorsFor(this)[fm::style::Token::Fg2]);
        title_->setPalette(Palette);
        title_->setText(title_->fontMetrics().elidedText(Caption, Qt::ElideMiddle, qMax(0, Available)));
        title_->setAlignment((Narrow ? Qt::AlignHCenter : Qt::AlignRight) | Qt::AlignVCenter);
        title_->setToolTip(Caption);
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        using fm::style::Token;
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter P(this);
        P.fillRect(rect(), Colors[Token::Win]);
        P.fillRect(0, height() - 1, width(), 1, Colors[Token::Line]);
    }
private:
    VideoPanelButton *back_, *follow_, *close_;
    QLabel* title_;
};
}

CQuickView::CQuickView( QWidget* Parent, Qt::WindowFlags f )
    : CViewT( Parent, f )
{
    vbox_ = new QVBoxLayout;
    viewMode_ = VM_QUICK;

    setLayout( vbox_ );
    vbox_->setContentsMargins( 0, 0, 0, 0 );
    // 도구 줄의 세 동작은 명령(hc.viewer.returnFocus · followSelection · close)과 같은 키를 쓴다 — refreshKeys.
    closeAction_ = new QAction(tr("미리 보기 닫기"), this); addAction(closeAction_);
    connect(closeAction_, &QAction::triggered, this, &CQuickView::CloseRequested);
    returnAction_ = new QAction(tr("파일 패널로"), this); addAction(returnAction_);
    connect(returnAction_, &QAction::triggered, this, &CQuickView::ReturnFocusRequested);
    followAction_ = new QAction(tr("선택 따라가기"), this); addAction(followAction_);
    connect(followAction_, &QAction::triggered, this, &CQuickView::FollowSelection);
    connect(&resume_, &QTimer::timeout, this, [this] {
        QString Error;
        if (surface_ && surface_->Settled(Error)) finishResume(Error);
    });
    vbox_->setSpacing( 0 );
    bar_ = new CPreviewToolBar(returnAction_, followAction_, closeAction_, this);
    vbox_->addWidget(bar_);
    bar_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(bar_, &QWidget::customContextMenuRequested, this, [this](const QPoint& At) { if (auto* Menu = OptionsMenu()) Menu->popup(bar_->mapToGlobal(At)); });
    connect(bar_, &CPreviewToolBar::stepRequested, this, [this](int Delta) {
        // 문서 안에 들어가 있었으면 목록으로 나온다. 고친 문서면 단추가 잠겨 있다.
        if (inside_) emit ReturnFocusRequested();
        if (Unpin()) emit StepRequested(Delta);
    });
    connect(bar_, &CPreviewToolBar::saveRequested, this, [this] { if (surface_) surface_->Execute("save"); });
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* Focus) {
        if (!video_ || !Focus || Focus->window() != window()) return;
        entered_ = isAncestorOf(Focus);
        updateVideoBar();
    });
    connect(TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &CQuickView::refreshKeys);
    refreshKeys();
    // The keyboard can enter an EPUB reader or a plugin process without a Qt focus change here; poll it.
    foreignInputTimer_.setInterval(25);
    connect(this, &CQuickView::ReturnFocusRequested, this, [this] { entered_ = false; });
    connect(&foreignInputTimer_, &QTimer::timeout, this, &CQuickView::updateForeignKeys);
    foreignInputTimer_.start();
    qApp->installNativeEventFilter(this);
}

void CQuickView::FollowSelection()
{
    if (video_) return;
    if (surface_ && (held_ || (IsPinned() && !surface_->CanUnpin()))) {
        surface_->ResumeFollowing();
        return;
    }
    // 같은 항목이면 페이지와 확대 상태를 그대로 둔다. 선택 비교는 파일 패널이 맡는다.
    emit ReturnFocusRequested();
    if (Unpin()) emit FollowSelectionRequested(false);
}

void CQuickView::refreshKeys()
{
    std::array<QKeyCombination, ForeignKeyCount> Keys; Keys.fill(QKeyCombination(Qt::Key_unknown));
    const auto Values = TyStCommandMgr::GetInstance()->Retrieve();
    for (auto It = Values.cbegin(); It != Values.cend(); ++It) {
        const auto Id = hc::ui::CommandId(It.value());
        const int Slot = Id == "hc.viewer.returnFocus" ? ForeignReturn : Id == "hc.viewer.followSelection" ? ForeignFollow
            : Id == "hc.viewer.close" ? ForeignClose : Id == "hc.viewer.quick" ? ForeignQuick
            : Id == "hc.viewer.fullscreen" ? ForeignFullscreen
            : Id != "hc.panel.toggleSolo" ? -1 : It.key().keyboardModifiers() == Qt::NoModifier ? ForeignSoloPlain : ForeignSolo;
        if (Slot >= 0 && Keys[Slot].key() == Qt::Key_unknown) Keys[Slot] = It.key();
    }
    releaseForeignKeys();
    for (int Slot = 0; Slot < ForeignKeyCount; ++Slot) foreignKeys_[Slot] = ForeignKey{Keys[Slot]};
    returnKey_ = Keys[ForeignReturn];
    const auto Bind = [](QAction* Action, const QString& Label, QList<QKeySequence> Sequences) {
        Sequences.removeAll(QKeySequence{});
        QStringList Names;
        for (const auto& Sequence : Sequences) Names.append(Sequence.toString(QKeySequence::NativeText));
        Action->setShortcuts(Sequences);
        Action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        Action->setToolTip(tr("%1: %2").arg(Label, Names.isEmpty() ? tr("단축키 없음") : Names.join(", ")));
    };
    const auto Sequence = [](QKeyCombination Key) { return Key.key() == Qt::Key_unknown ? QKeySequence{} : QKeySequence(Key); };
    Bind(returnAction_, tr("파일 패널로"), {Sequence(Keys[ForeignReturn])});
    Bind(followAction_, tr("선택 따라가기"), {Sequence(Keys[ForeignFollow])});
    // 미리 보기 안에서는 빠른 보기 키(Ctrl+Q)로도 닫는다(열 때와 같은 키).
    QList<QKeySequence> Close{Sequence(Keys[ForeignClose])};
    const auto Toggle = Sequence(Keys[ForeignQuick]);
    if (!Close.contains(Toggle)) Close.append(Toggle);
    Bind(closeAction_, tr("미리 보기 닫기"), Close);
    if (surface_) surface_->SetReturnKey(returnKey_);
    refreshBar();
}

void CQuickView::describe(const hc::storage::EntrySnapshot& Entry)
{
    entry_.name_ = QString::fromStdString(Entry.name_);
    entry_.size_ = Entry.directory_ ? -1 : qint64(Entry.size_);
    // 압축 파일 안이면 압축 파일의 경로까지 보인다.
    const auto Root = QDir::toNativeSeparators(QString::fromStdString(Entry.locator_.root_));
    const auto Cut = Root.endsWith('\\' + entry_.name_) ? Root.size() - entry_.name_.size() - 1 : Root.size();
    entry_.folder_ = Root.left(Cut);
    if (entry_.folder_.size() == 2 && entry_.folder_.endsWith(':')) entry_.folder_ += '\\';
    refreshBar();
}

void CQuickView::refreshBar()
{
    if (!bar_) return;
    const auto Info = surface_ && surface_->isVisibleTo(this) && surface_->IsReady() ? surface_->CurrentDocument() : QtViewerSurface::DocumentInfo{};
    // 그림을 넘겨 보면 문서의 이름이 처음 연 파일과 달라진다. 크기는 그 파일의 것을 다시 읽는다.
    auto Name = entry_.name_; auto Size = entry_.size_;
    if (!Info.name_.isEmpty() && Info.name_ != Name && Info.kind_ == "image") {
        Name = Info.name_;
        const QFileInfo File(Info.path_); Size = File.isAbsolute() && File.isFile() ? File.size() : -1;
    }
    const bool Pinned = IsPinned();
    CPreviewToolBar::State State;
    State.solo_ = solo_; State.following_ = !Pinned; State.inside_ = inside_;
    // 보관한 문서를 다시 여는 동안에는 표면이 아직 없다.
    State.held_ = Pinned && (Info.dirty_ || !surface_ || !surface_->CanUnpin()); State.save_ = Info.dirty_;
    State.current_ = current_; State.total_ = total_;
    State.folder_ = entry_.folder_;
    QStringList Detail;
    if (Info.imageSize_.isValid() && !Info.imageSize_.isEmpty()) Detail << QStringLiteral("%1×%2").arg(Info.imageSize_.width()).arg(Info.imageSize_.height());
    if (Info.kind_ == "pdf" && Info.total_ > 0) Detail << tr("%1쪽").arg(Info.total_);
    if (Size >= 0) Detail << GetFormattedSizeText(Size, static_cast<TyEnSizeStyle>(hc::settings::AppSettings().SizeStyle(false)));
    State.detail_ = Detail.join(" · ");
    const auto KeyText = [](const QAction* Action) { return Action->shortcuts().isEmpty() ? QString{} : Action->shortcuts().constLast().toString(QKeySequence::NativeText); };
    State.returnKey_ = returnAction_->shortcut().toString(QKeySequence::NativeText); State.closeKey_ = KeyText(closeAction_);
    bar_->SetState(State);
    static const QSet<QString> Kinds{"image", "text", "markdown", "rst", "epub", "pdf"};
    const bool Fullscreen = video_ ? !video_->IsAway() : Kinds.contains(Info.kind_);
    const auto Hint = Info.reading_ ? tr("%1을 누르면 쪽 넘기기") : !video_ && Fullscreen && Info.kind_ != "image" ? tr("%1으로 문서 안으로") : QString{};
    const bool Document = video_ ? false : Info.kind_.isEmpty() ? document_ : Info.kind_ != "image";
    if (std::exchange(modified_, Info.dirty_) != Info.dirty_ | std::exchange(document_, Document) != Document | std::exchange(canFullscreen_, Fullscreen) != Fullscreen
        | std::exchange(title_, Name) != Name | std::exchange(enterHint_, Hint) != Hint) emit Changed();
}

void CQuickView::SetSolo(bool Solo)
{
    if (std::exchange(solo_, Solo) == Solo) return;
    updateVideoBar();
    refreshBar();
}

void CQuickView::SetPosition(qint64 Current, qint64 Total)
{
    if (current_ == Current && total_ == Total) return;
    current_ = Current; total_ = Total; refreshBar();
}

bool CQuickView::CanFullscreen() const { return video_ ? !video_->IsAway() : canFullscreen_; }

void CQuickView::ToggleVideoFullscreen()
{
    if (video_ && !video_->IsAway()) video_->ToggleFullscreen();
}

void CQuickView::SetVideoAway(bool Away)
{
    if (!video_) return;
    video_->SetAway(Away);
    if (canFullscreen_ == Away) refreshBar();
}

void CQuickView::SetFullscreen(bool Active, const QString& Key)
{
    fullscreen_ = Active; fullscreenKey_ = Key;
    bar_->setVisible(!Active);
    if (surface_) surface_->SetFullscreen(Active, Key);
}

QString CQuickView::DocumentPath() const { return surface_ && surface_->IsReady() ? surface_->CurrentDocument().path_ : QString{}; }

QList<hc::ui::DocumentKey> CQuickView::DocumentKeys() const
{
    return !video_ && surface_ && surface_->IsReady() ? surface_->DocumentKeys() : QList<hc::ui::DocumentKey>{};
}

void CQuickView::RunDocumentKey(const QString& Id) { if (surface_) surface_->RunDocumentKey(Id); }

bool CQuickView::Unpin()
{
    if (surface_ && !surface_->Unpin()) return false;
    release();
    entered_ = false; refreshBar();
    return true;
}

void CQuickView::SetFilePath( const QString& FilePath )
{
    filePath_ = FilePath;
}

void CQuickView::showEvent( QShowEvent* event )
{
    if (surface_ || filePath_.isEmpty()) { CViewT::showEvent(event); return; }
    do
    {
        if( event->spontaneous() == false && isInitOnce_ == false )
        {
            const auto StPlugInMgr = TyStPlugInMgr::GetInstance();
            const auto Menu = new QMenu;
            Menu->setFocus( Qt::ActiveWindowFocusReason );
            Menu->setFocusPolicy( Qt::StrongFocus );
            Menu->setFont( QApplication::font("QMenu") );
            Menu->deleteLater();

            StPlugInMgr->ConstructWLXMenu( Menu, filePath_ );

            bool IsLoadWLX = false;
            for( const auto& Ac : Menu->actions() )
            {
                TySpWLX Viewer = Ac->data().value< TySpWLX >();

                externalViewer_ = new CExternalViewer;
                externalViewer_->SetFilePath( filePath_ );
                externalViewer_->SetWLX( Viewer );

                if( externalViewer_->Initialize() == false )
                {
                    externalViewer_->deleteLater();
                    continue;
                }

                vbox_->addWidget( externalViewer_ );
                IsLoadWLX = true;
            }

            if( IsLoadWLX == false )
            {
                internalViewer_ = new CInternalViewer;
                internalViewer_->SetFilePath( filePath_ );
                vbox_->addWidget( internalViewer_ );
            }
            
            isInitOnce_ = true;
        }

    } while( false );

    CViewT::showEvent( event );
}

void CQuickView::SetContent(QtViewerHost& Host, std::shared_ptr<hc::storage::IContentSource> Source,
    std::shared_ptr<hc::storage::IWritableStorage> Writer)
{
    if (IsPinned() || !Source) return;
    closeVideo();
    delete std::exchange(audioInformation_, nullptr);
    cancelProbe(); entered_ = false;
    const auto Entry = Source->Describe();
    describe(Entry);
    const auto Extension = QFileInfo(QString::fromStdString(Entry.name_)).suffix().toLower().toStdString();
    const auto& Formats = hc::document::DocumentExtensions;
    if (Entry.directory_ || std::find(Formats.begin(), Formats.end(), Extension) != Formats.end()) {
        openContent(Host, std::move(Source), std::move(Writer), false); return;
    }
    const auto Generation = probeGeneration_;
    // The first bytes of a local file answer within a few milliseconds. Keep the shown document until then
    // instead of closing its helper for a message nobody can read; a slow source still explains the wait.
    const auto Checking = tr("파일 형식을 확인하는 중…\n\n%1").arg(QString::fromStdString(Entry.name_));
    if (!surface_ || surface_->isHidden()) showInformation(Checking);
    else QTimer::singleShot(150, this, [this, Generation, Checking] {
        if (Generation != probeGeneration_ || IsPinned()) return;
        if (surface_) { surface_->Close(); surface_->hide(); }
        showInformation(Checking);
    });
    const auto Stop = probeStop_.get_token();
    auto* Watcher = new QFutureWatcher<bool>(this);
    connect(Watcher, &QFutureWatcher<bool>::finished, this,
        [this, Watcher, Generation, HostGuard = QPointer<QtViewerHost>(&Host), Source, Writer] {
        const auto TextContent = Watcher->result(); Watcher->deleteLater();
        if (Generation != probeGeneration_ || !HostGuard || IsPinned()) return;
        cancelProbe();
        openContent(*HostGuard, Source, Writer, TextContent);
    });
    Watcher->setFuture(QtConcurrent::run([Source, Stop] {
        hc::storage::OperationContext Context; Context.stopToken_ = Stop;
        Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        Context.maxReadBytes_ = 64 * 1024;
        return hc::document::ProbeDocumentText(*Source, Context);
    }));
}
CQuickView::~CQuickView()
{
    qApp->removeNativeEventFilter(this); releaseForeignKeys();
    cancelProbe();
}
QMenu* CQuickView::OptionsMenu() const { return surface_ ? surface_->OptionsMenu() : nullptr; }
bool CQuickView::HasKeyboard() const
{
    // inside_ 는 타이머로 살핀다. 그 사이 포커스가 HC 의 다른 화면으로 옮겨 갔으면 이미 문서 밖이다.
    const auto* Focus = QApplication::focusWidget();
    if (video_) return Focus && (Focus == video_ || video_->isAncestorOf(Focus));
    return inside_ && (!Focus || Focus == this || isAncestorOf(Focus));
}
void CQuickView::updateForeignKeys()
{
    const auto Root = isVisible() ? GetAncestor(reinterpret_cast<HWND>(window()->internalWinId()), GA_ROOT) : nullptr;
    const auto Foreground = GetForegroundWindow();
    // A click into a child of another process inside the preview enters it as Tab does: the click reaches neither
    // HyperCommander nor the plugin host, and the EPUB reader takes no focus from it while HyperCommander is in front.
    // A drag that began elsewhere (files from the list, a splitter) only passes over it.
    const auto Pressed = [](int Button) { return (GetAsyncKeyState(Button) & 0x8000) != 0; };
    const bool Swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const bool Left = Pressed(Swapped ? VK_RBUTTON : VK_LBUTTON), Down = Left || Pressed(Swapped ? VK_LBUTTON : VK_RBUTTON) || Pressed(VK_MBUTTON);
    const bool Began = !std::exchange(mouseDown_, Down) && Down;
    if (entered_ || !Root) pressedInside_ = false;
    else if (Began) {
        POINT Cursor{}; DWORD Process = 0;
        const auto Under = GetCursorPos(&Cursor) ? WindowFromPoint(Cursor) : nullptr;
        // The built-in viewer is disabled until the preview is entered: the press lands on the parent window kept for it.
        const auto* Own = Under ? QWidget::find(reinterpret_cast<WId>(Under)) : nullptr;
        pressedInside_ = Under && GetWindowThreadProcessId(Under, &Process)
            && (Process != GetCurrentProcessId() || (Own && isAncestorOf(Own) && Own->objectName() == QLatin1String("hc.wlx.native-parent")))
            && GetAncestor(Under, GA_ROOT) == Root && rect().contains(mapFromGlobal(QCursor::pos()));
    }
    // Moving the keyboard while the left button is down makes Qt in the plugin host drop the click on its button.
    // A click that also activates HyperCommander enters once HyperCommander is in front.
    if (pressedInside_ && !Left && Foreground && GetAncestor(Foreground, GA_ROOT) == Root) {
        pressedInside_ = false; EnsureKeyboardFocusOnView(); return;
    }
    // The reader can make its own child the foreground window, so compare roots. Another application keeps its keys.
    bool Inside = false;
    GUITHREADINFO Info{sizeof(GUITHREADINFO)};
    const bool AnyKey = std::any_of(foreignKeys_.cbegin(), foreignKeys_.cend(), [](const ForeignKey& Key) { return Key.key_.key() != Qt::Key_unknown; });
    if (AnyKey && Root && Foreground && GetAncestor(Foreground, GA_ROOT) == Root
        && GetGUIThreadInfo(GetWindowThreadProcessId(Foreground, nullptr), &Info) && Info.hwndFocus) {
        DWORD Process = 0; GetWindowThreadProcessId(Info.hwndFocus, &Process);
        // HC's own widgets in the preview get the bar's actions. A foreign child belongs to the HC widget nearest above it.
        const auto Desktop = GetDesktopWindow();
        for (auto Window = GetAncestor(Info.hwndFocus, GA_PARENT); Process != GetCurrentProcessId() && Window && Window != Desktop;
             Window = GetAncestor(Window, GA_PARENT))
            if (auto* Owner = QWidget::find(reinterpret_cast<WId>(Window))) { Inside = Owner == this || isAncestorOf(Owner); break; }
    }
    const auto* Focus = Root && !Inside ? QApplication::focusWidget() : nullptr;
    const bool Own = Focus && Focus != this && isAncestorOf(Focus) && !bar_->isAncestorOf(Focus) && entered_;
    if (const bool Now = (Inside && entered_) || Own; std::exchange(inside_, Now) != Now) { refreshBar(); emit Changed(); }
    if (!Inside) { releaseForeignKeys(); for (auto& Key : foreignKeys_) Key.refused_ = false; return; }
    // Neither Tab, a click nor a key in the plugin's window: the preview took the keyboard itself.
    if (!entered_ && !pressedInside_ && !(surface_ && surface_->WasInteracted())) { emit ReturnFocusRequested(); return; }
    // Ids below 0xC000 are the application's. The global shortcuts count up from 0x4000.
    static int Next = 0;
    for (auto& Key : foreignKeys_) {
        if (Key.hotKeyId_ || Key.refused_ || Key.key_.key() == Qt::Key_unknown) continue;
        const auto Native = hc::ui::ToNativeHotKey(Key.key_);
        const int Id = 0xB800 + (Next++ % 0x800);
        // Refused when a global shortcut or another application already holds the key; that owner then gets it.
        if (Native.virtualKey_ && RegisterHotKey(nullptr, Id, Native.modifiers_ | MOD_NOREPEAT, Native.virtualKey_)) Key.hotKeyId_ = Id;
        else Key.refused_ = true;
    }
}
void CQuickView::releaseForeignKeys()
{
    for (auto& Key : foreignKeys_)
        if (Key.hotKeyId_) UnregisterHotKey(nullptr, std::exchange(Key.hotKeyId_, 0));
}
bool CQuickView::nativeEventFilter(const QByteArray&, void* Message, qintptr* Result)
{
    const auto* Event = static_cast<MSG*>(Message);
    if (Event->message != WM_HOTKEY) return false;
    const auto Found = std::find_if(foreignKeys_.cbegin(), foreignKeys_.cend(),
        [Event](const ForeignKey& Key) { return Key.hotKeyId_ && int(Event->wParam) == Key.hotKeyId_; });
    if (Found == foreignKeys_.cend()) return false;
    const auto Slot = int(std::distance(foreignKeys_.cbegin(), Found));
    // Thread hotkeys arrive without result storage.
    if (Result) *Result = 0;
    releaseForeignKeys();
    // Leave the dispatcher first: the receiver moves the Win32 focus and may close this view.
    QTimer::singleShot(0, this, [this, Slot] {
        if (Slot == ForeignFollow) FollowSelection();
        else if (Slot == ForeignClose || Slot == ForeignQuick) emit CloseRequested();
        else if (Slot == ForeignFullscreen) emit FullscreenKeyPressed();
        else if (Slot == ForeignSoloPlain || Slot == ForeignSolo) emit SoloKeyPressed(Slot == ForeignSolo);
        else emit ReturnFocusRequested();
    });
    return true;
}
void CQuickView::cancelProbe()
{
    probeStop_.request_stop(); probeStop_ = std::stop_source{}; ++probeGeneration_;
}
void CQuickView::openContent(QtViewerHost& Host, std::shared_ptr<hc::storage::IContentSource> Source,
    std::shared_ptr<hc::storage::IWritableStorage> Writer, bool TextContent, const QString& Session)
{
    if ((Session.isEmpty() && IsPinned()) || !Source) return;
    const auto Entry = Source->Describe();
    informationText_ = tr("파일 정보\n\n이름: %1\n위치: %2\n크기: %3 byte")
        .arg(QString::fromStdString(Entry.name_), QString::fromStdString(Entry.locator_.root_)).arg(Entry.size_);
    const auto Handlers = hc::document::SharedHandlerCatalog(hc::settings::AppSettings());
    const auto& Catalog = *Handlers;
    const auto& Default = Catalog.defaultView_;
    hc::document::HandlerSelection Selection; Selection.names_ = {Entry.name_}; Selection.textContent_ = {TextContent};
    const auto Resolution = hc::document::DocumentHandlerResolver::Resolve(Catalog.registry_, hc::document::DocumentIntent::View, Selection, Default);
    std::vector<QtViewerSurface::PluginViewerChoice> Choices;
    for (const auto& Id : Resolution.candidates_) {
        const auto& Target = Catalog.targets_.at(Id);
        if (Target.descriptor_.kind_ != hc::document::HandlerKind::Plugin) continue;
        // 보관본은 그것을 만든 내장 뷰어만 열 수 있다.
        if (!Session.isEmpty() && Id != "builtin.hyperviewer") continue;
        auto Options = Target.plugin_; Options.writer_ = Writer; Options.sessionId_ = Session;
        Choices.push_back({QString::fromStdString(Id), QString::fromStdString(Target.descriptor_.name_), std::move(Options), {}});
    }
    if (Choices.empty()) {
        if (!Session.isEmpty()) finishResume("viewer-no-match");
        SetInformation(informationText_); return;
    }
    if (information_) information_->hide();
    if (!surface_)
    {
        surface_ = Host.CreateSurface(this); vbox_->addWidget(surface_); setFocusProxy(surface_);
        // While this panel is open, folders and unsupported files only pause the preview.
        Host.HoldPreview(this);
        connect(surface_, &QtViewerSurface::CloseRequested, this, &CQuickView::CloseRequested);
        connect(surface_, &QtViewerSurface::ReturnFocusRequested, this, &CQuickView::ReturnFocusRequested);
        connect(surface_, &QtViewerSurface::FollowSelectionRequested, this, [this](bool Closed) { release(); emit FollowSelectionRequested(Closed); });
        connect(surface_, &QtViewerSurface::FullscreenRequested, this, &CQuickView::FullscreenRequested);
        connect(surface_, &QtViewerSurface::DocumentInfoChanged, this, &CQuickView::refreshBar);
        surface_->SetFullscreen(fullscreen_, fullscreenKey_);
        connect(surface_, &QtViewerSurface::Failed, this, [this](const QString& Code) {
            if (resume_.isActive()) finishResume(Code);
            if (!IsPinned()) SetInformation(Code == "viewer-no-match" ? informationText_
                : informationText_ + tr("\n\n미리보기를 열 수 없습니다: %1").arg(hc::ui::ErrorText(Code)));
        });
    }
    surface_->show(); setFocusProxy(surface_);
    refreshKeys();
    surface_->OpenPreview(std::move(Source), std::move(Choices));
    refreshBar();
}

void CQuickView::SetInformation(const QString& Information)
{
    if (IsPinned()) return;
    closeVideo();
    delete std::exchange(audioInformation_, nullptr);
    cancelProbe();
    if (surface_) { surface_->Close(); surface_->hide(); }
    showInformation(Information);
    refreshBar();
}
void CQuickView::showInformation(const QString& Information)
{
    if (!information_) {
        auto* Label = new QLabel(this);
        Label->setObjectName("hc.quickInformation");
        Label->setTextFormat(Qt::PlainText);
        Label->setWordWrap(true);
        Label->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        Label->setMargin(12);
        Label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        Label->setFocusPolicy(Qt::StrongFocus);
        information_ = Label; vbox_->addWidget(Label);
    }
    static_cast<QLabel*>(information_)->setText(Information);
    information_->show(); setFocusProxy(information_);
}
void CQuickView::SetAudioInformation(hc::audio::AudioSession& Session, const hc::storage::EntrySnapshot& Entry, const QString& Path)
{
    if (IsPinned()) return;
    const auto Name = QString::fromUtf8(Entry.name_);
    const auto Kind = hc::audio::IsCueSheet(Name) ? tr("큐시트") : tr("오디오 파일");
    const auto File = Kind + "\n\n" + tr("이름: %1\n위치: %2\n크기: %3")
        .arg(Name, Path, QLocale().formattedDataSize(qint64(Entry.size_)));
    SetInformation(File);
    describe(Entry);
    audioInformation_ = new QObject(this);
    const auto Refresh = [this, &Session, File, Path, Key = hc::workspace::SelectionKey(Entry)] {
        const auto* Track = Session.Current();
        if (!Track || Track->key_ != Key || Track->path_ != Path) return;

        const auto& Metadata = Session.Metadata();
        QStringList Fields;
        if (!Metadata.title_.isEmpty()) Fields << tr("제목: %1").arg(Metadata.title_);
        if (!Metadata.artist_.isEmpty()) Fields << tr("아티스트: %1").arg(Metadata.artist_);
        if (!Metadata.album_.isEmpty()) Fields << tr("앨범: %1").arg(Metadata.album_);
        if (Session.Duration() >= 0) Fields << tr("재생 시간: %1").arg(hc::audio::FormatDuration(Session.Duration()));
        if (!Metadata.codec_.isEmpty()) Fields << tr("코덱: %1").arg(Metadata.codec_);
        if (Metadata.bitRate_ > 0) Fields << tr("비트레이트: %1 kbps").arg(Metadata.bitRate_ / 1000);
        if (!Session.ErrorText().isEmpty()) Fields << Session.ErrorText();
        auto* Label = static_cast<QLabel*>(information_);
        const auto Text = Fields.isEmpty() ? File : File + "\n\n" + Fields.join('\n');
        if (Label->text() != Text) Label->setText(Text);
    };
    connect(&Session, &hc::audio::AudioSession::sigTrackChanged, audioInformation_, Refresh);
    connect(&Session, &hc::audio::AudioSession::sigStateChanged, audioInformation_, Refresh);
    connect(&Session, &hc::audio::AudioSession::sigPositionChanged, audioInformation_,
        [&Session, Refresh, Duration = Session.Duration()](qint64) mutable {
            const auto Current = Session.Duration();
            if (std::exchange(Duration, Current) != Current) Refresh();
        });
    Refresh();
}
void CQuickView::paintEvent(QPaintEvent* Event)
{
    CViewT::paintEvent(Event);
    if (!video_) return;
    QPainter Painter(this);
    Painter.setPen(fm::style::themeColorsFor(this)[fm::style::Token::Line]);
    Painter.drawRect(rect().adjusted(0, 0, -1, -1));
}

void CQuickView::resizeEvent(QResizeEvent* Event)
{
    CViewT::resizeEvent(Event);
    if (video_) updateVideoBar();
}

void CQuickView::updateVideoBar()
{
    if (!video_ || !videoBar_) return;
    // In solo mode the common strip provides the cursor position and step buttons.
    bar_->setVisible(solo_);
    videoBar_->setVisible(!solo_);
    if (!solo_) static_cast<VideoPanelBar*>(videoBar_)->SetTitle(width() - 2, entered_, videoName_, videoSize_);
}

void CQuickView::closeVideo()
{
    emit VideoClosed();
    delete std::exchange(videoProgress_, nullptr);
    if (!video_) return;
    auto* Old = std::exchange(video_, nullptr);
    if (Old->Fullscreen()) Old->ToggleFullscreen();
    Old->hide();
    Old->deleteLater();
    videoBar_->hide();
    bar_->show();
    vbox_->setContentsMargins(0, 0, 0, 0);
    vbox_->setSpacing(-1);
    entered_ = false;
    refreshBar();
}

void CQuickView::ShowVideoProgress(const QString& Text, int Percent)
{
    if (!videoProgress_) {
        SetInformation(Text);
        videoProgress_ = new QWidget(this);
        auto* Row = new QHBoxLayout(videoProgress_);
        Row->addWidget(new QProgressBar(videoProgress_));
        auto* Cancel = new QPushButton(tr("취소"), videoProgress_);
        Cancel->setObjectName("hc.cancelVideo");
        connect(Cancel, &QPushButton::clicked, this, [this, Progress = QPointer<QWidget>(videoProgress_)] {
            if (Progress && Progress == videoProgress_) emit VideoCancelled();
        }, Qt::QueuedConnection);
        Row->addWidget(Cancel);
        vbox_->addWidget(videoProgress_);
    }
    auto* Progress = videoProgress_->findChild<QProgressBar*>();
    Progress->setRange(0, Percent < 0 ? 0 : 100);
    Progress->setValue(qMax(0, Percent));
}

hc::video::VideoPlayerWidget* CQuickView::SetVideo(hc::video::IVideoSession* Session, const QString& Name, qint64 Size, bool Network,
    const hc::storage::EntrySnapshot* Entry)
{
    using Player = hc::video::VideoPlayerWidget;
    cancelProbe();
    delete std::exchange(audioInformation_, nullptr);
    delete std::exchange(videoProgress_, nullptr);
    if (surface_ && !surface_->isHidden()) { surface_->Close(); surface_->hide(); }
    if (information_) information_->hide();
    if (!video_) {
        video_ = new Player(Session, Player::Mode::Panel, this);
        video_->setObjectName("hc.quickVideo");
        vbox_->setContentsMargins(1, 1, 1, 1);
        vbox_->setSpacing(0);
        vbox_->addWidget(video_, 1);
        setFocusProxy(video_);
        if (!videoBar_) {
            videoBar_ = new VideoPanelBar(this, returnAction_, followAction_, closeAction_);
            hc::video::BindVideoStyle(videoBar_, [this] { updateVideoBar(); });
            vbox_->insertWidget(0, videoBar_);
        }
        connect(video_, &Player::KeyForwarded, this, [this](QKeyCombination Key) {
            // The player's full-screen window does not inherit the main window's shortcuts.
            if (!video_ || !video_->Fullscreen()) return;
            const auto Id = hc::ui::CommandId(TyStCommandMgr::GetInstance()->Retrieve().value(Key));
            if (Id == "hc.viewer.fullscreen") ToggleVideoFullscreen();
            else if (Id == "hc.panel.toggleSolo" || Id == "hc.panel.showBoth") {
                ToggleVideoFullscreen();
                emit ShowBothRequested();
            }
        });
        connect(video_, &Player::FocusEntered, this, [this] { entered_ = true; updateVideoBar(); });
        video_->show();
    }
    videoName_ = Name;
    videoSize_ = Size < 0 ? QString{} : QLocale::c().formattedDataSize(Size);
    video_->SetMedia(Name, Network);
    if (Entry) describe(*Entry);
    else {
        entry_.name_ = Name;
        entry_.folder_.clear();
        entry_.size_ = Size;
        refreshBar();
    }
    updateVideoBar();
    return video_;
}

bool CQuickView::RequestClose() { return !surface_ || surface_->RequestClose(); }
bool CQuickView::HasChanges() const { return surface_ && surface_->HasChanges(); }
bool CQuickView::IsClean() const { return !surface_ || surface_->CanUnpin(); }
bool CQuickView::AsksItself() const { return surface_ && surface_->AsksToClose() && !surface_->HasChanges(); }
std::optional<hc::ui::UnsavedItem> CQuickView::Content() const { return surface_ ? surface_->Content() : std::nullopt; }
bool CQuickView::NeedsReply() const { return !video_ && surface_ && surface_->NeedsReply(); }
hc::ui::CloseReply CQuickView::Retire(const std::optional<hc::ui::UnsavedItem>& Approved) { return surface_ ? surface_->Retire(Approved) : hc::ui::CloseReply::Closed; }
void CQuickView::KeepOpen() { if (surface_) surface_->KeepOpen(); }
bool CQuickView::IsPinned() const { return !video_ && (held_ || (surface_ && surface_->IsPinned())); }
std::optional<hc::ui::UnsavedDocument> CQuickView::Unsaved() const
{
    return !video_ && surface_ ? surface_->Unsaved() : std::nullopt;
}
void CQuickView::Resume(QtViewerHost& Host, const hc::storage::Locator& At, const QString& Session)
{
    using namespace hc::storage;
    using Input = std::pair<std::shared_ptr<IContentSource>, std::shared_ptr<IWritableStorage>>;
    closeVideo();
    delete std::exchange(audioInformation_, nullptr);
    cancelProbe(); entered_ = false; held_ = true;
    EntrySnapshot Entry;
    Entry.locator_ = At;
    Entry.name_ = QFileInfo(QDir::fromNativeSeparators(QString::fromStdString(At.root_))).fileName().toStdString();
    describe(Entry);
    showInformation(tr("고치던 문서를 여는 중…\n\n%1").arg(QString::fromStdString(Entry.name_)));
    const auto Generation = probeGeneration_;
    const auto Open = [this, Generation, HostGuard = QPointer<QtViewerHost>(&Host), At, Session](Input Found) {
        if (Generation != probeGeneration_ || !HostGuard) return;
        cancelProbe();
        // 원본에 닿지 못하면 경로만 넘긴다. 뷰어가 복구 사본을 열고 원본에는 쓰지 않는다.
        if (!Found.first) Found.first = hc::plugins::PluginViewerService::NetworkSessionSource(QDir::fromNativeSeparators(QString::fromStdString(At.root_)));
        resume_.start(100);
        if (Found.first) openContent(*HostGuard, std::move(Found.first), std::move(Found.second), true, Session);
        else finishResume("document-source-unavailable");
    };
    const auto Stop = probeStop_.get_token();
    auto* Watcher = new QFutureWatcher<Input>(this);
    connect(Watcher, &QFutureWatcher<Input>::finished, this, [Watcher, Open] { Watcher->deleteLater(); Open(Watcher->result()); });
    Watcher->setFuture(QtConcurrent::run([At, Stop]() -> Input {
        OperationContext Context; Context.stopToken_ = Stop;
        auto Reader = MakeNativeReadProvider(At.kind_);
        auto Found = Reader->Resolve(At, Context).get();
        if (!Found.HasValue()) return {};
        return {std::make_shared<ProviderContentSource>(Reader, Found.Value()), MakeNativeWritableStorage(At.kind_, Reader)};
    }));
    // 꺼진 서버의 이름 조회는 Windows 가 오래 붙든다.
    QTimer::singleShot(2000, this, [Open] { Open({}); });
}
void CQuickView::finishResume(const QString& Error)
{
    resume_.stop();
    if (!Error.isEmpty()) held_ = false;
    refreshBar();
    emit Resumed(Error);
}
void CQuickView::release()
{
    resume_.stop();
    if (!std::exchange(held_, false)) return;
    refreshBar();
    emit Released();
}
void CQuickView::CloseView()
{
    release();
    closeVideo();
    delete std::exchange(audioInformation_, nullptr);
    cancelProbe();
    if (surface_) surface_->Close();
    if (information_) information_->hide();
}
void CQuickView::EnsureKeyboardFocusOnView() const
{
    entered_ = true;
    if (surface_ && surface_->isVisible()) surface_->EnterPreview();
    if (focusProxy()) focusProxy()->setFocus();
    const_cast<CQuickView*>(this)->refreshBar();
}

////int CmpPanel::InitializeGrid()
////{
////    Model->SetRoot( "C:" );
////    Model->SetCurrentPath( "\\" );
////    connect( Model, &FSModel::sigChangedDirectory, this, &CmpPanel::oo_ChangedDirectory );
////
////    Model->ChangeDirectory( QModelIndex() );
////    
////    return currentIndex;
////}
////



void CGridView::SetAutomaticColumns(bool Automatic)
{
    automaticColumnRule_ = -1;
    manualColumns_ = !Automatic; automaticColumnsSignature_.clear();
    automaticColumnsStop_.request_stop(); ++automaticColumnsGeneration_;
    requestPresentation(); emit sigViewSettingsChanged();
}
namespace {
struct AutomaticColumnQuery {
    QJsonObject columns_, policy_, library_, colors_;
    QHash<QString, QString> resolved_;
    QByteArray signature_;
};

std::optional<AutomaticColumnQuery> automaticColumnQuery(const CFSModel& Model, const QString& Path, bool BeforeListing)
{
    AutomaticColumnQuery Query;
    const auto Committed = hc::settings::AppSettings().CommittedObject();
    Query.columns_ = Committed["columns"].toObject();
    Query.policy_ = Query.columns_.value(hc::columns::AutoSelectionKey).toObject();
    Query.library_ = hc::columns::WithBuiltInProfiles(Query.columns_.value("ColumnsV2/Profiles").toObject());
    if (Model.RecycleOthers()) hc::columns::ShowRecycleOwner(Query.library_);
    Query.colors_ = Committed["options"].toObject()["fileColorRules"].toObject();
    QJsonObject ResolvedSignature;
    for (const auto& Value : Query.policy_.value("rules").toArray()) {
        const auto Rule = Value.toObject();
        if (!Rule["enabled"].toBool()) continue;
        const auto Token = hc::shell::ParseFolderToken(Rule["path"].toString());
        using Kind = hc::shell::FolderToken::Kind;
        if (Token.kind_ == Kind::None || Token.kind_ == Kind::Invalid || Query.resolved_.contains(Token.token_)) continue;
        // Resolve the GUID path without asking the shell for its display label.
        if (BeforeListing && Token.kind_ != Kind::KnownFolder) return {};
        const auto Resolved = Token.kind_ == Kind::KnownFolder
            ? hc::shell::ResolveKnownFolderPath(Token.id_) : hc::shell::ResolveFolderToken(Token).path_;
        Query.resolved_.insert(Token.token_, Resolved);
        ResolvedSignature[Token.token_] = Resolved;
    }
    Query.signature_ = QByteArray::number(Model.DirectoryGeneration()) + Path.toUtf8() + QJsonDocument(Query.policy_).toJson(QJsonDocument::Compact)
        + QJsonDocument(Query.library_).toJson(QJsonDocument::Compact) + QJsonDocument(Query.colors_).toJson(QJsonDocument::Compact)
        + QJsonDocument(ResolvedSignature).toJson(QJsonDocument::Compact);
    return Query;
}
}

bool CGridView::canSelectAutomaticColumns() const
{
    if (model_ && model_->property("hc.git.columns").toBool()) return false;
    return columnAdapter_ && columnAdapter_->Writable() && !manualColumns_ && !applyingAutoColumns_
        && !publishingDirectoryColumns_ && !IsEditing() && !flatPresentation_;
}

namespace {
std::optional<hc::columns::ColumnProfile> changedAutomaticProfile(const std::optional<hc::columns::ColumnProfile>& Matched,
    const std::optional<hc::columns::ColumnProfile>& Base, hc::columns::ColumnProfile Comparable)
{
    auto Next = Matched ? Matched : Base;
    if (!Next) return {};
    // Re-evaluating the same automatic set must retain per-tab widths.
    if (Next->id_ == Comparable.id_) for (auto& Definition : Comparable.columns_)
        for (const auto& Expected : Next->columns_) if (Definition.id_ == Expected.id_) for (int Mode = 0; Mode < 3; ++Mode) {
            const bool Hidden = Definition.widths_[Mode].hidden_; Definition.widths_[Mode] = Expected.widths_[Mode]; Definition.widths_[Mode].hidden_ = Hidden;
        }
    if (hc::columns::EncodeProfile(*Next) == hc::columns::EncodeProfile(Comparable)) return {};
    return Next;
}
}

void CGridView::finishDirectoryColumns(CFSModel* Model, const hc::columns::ColumnProfile& Previous, const ColumnView& View, const QByteArray& Signature)
{
    hc::startup::Span Trace("listing.columns.apply");
    QScopedValueRollback Guard(groupingProjection_, true);
    auto Binding = View;
    Binding.profile_.sorts_ = Model->ColumnSorts();
    setColumnProfilePresentation(View.profile_);
    {
        hc::startup::Span Bind("listing.columns.bind");
        bindGridColumns(Binding);
        columnAdapter_->UseProfileWidths();
        columnAdapter_->Apply();
    }
    applyColumnProfileGrouping(Previous, View.profile_);
    groupedSelection_.clear();
    bool Grouped;
    {
        hc::startup::Span Group("listing.grouping.configure");
        Grouped = configureGrouping();
    }
    {
        hc::startup::Span Layout("listing.columns.layout");
        view_->endUpdate();
    }
    if (Grouped) {
        hc::startup::Span Expand("listing.grouping.expand");
        applyGroupExpansion();
    }
    automaticColumnsSignature_ = Signature;
    automaticColumnsStop_.request_stop();
    ++automaticColumnsGeneration_;
    publishingDirectoryColumns_ = false;
    emit sigAutomaticColumnsChanged(true);
}

void CGridView::connectAutomaticColumns(CFSModel* Model)
{
    connect(Model, &CFSModel::PrepareDirectoryColumns, this,
        [this, Model](const QString& Path, CFSModel::DirectoryColumnSelector& Select) {
            if (model_ != Model || !canSelectAutomaticColumns() || Model->IsSearchResults() || Model->HasPlaceholder()) return;
            if (Path.startsWith("sftp://") || Path.startsWith("wfx:")) return;
            hc::startup::Span Trace("listing.columns.plan");
            const auto Query = automaticColumnQuery(*Model, Path, true);
            if (!Query) return;
            const auto Generation = automaticColumnsGeneration_;
            const auto Previous = ColumnProfile();
            const QPointer<CGridView> Self(this);
            Select = [Self, Model, Generation, Previous, Base = automaticColumnsBase_, Query = *Query, Path, Bind = columnBinder()]
                (const std::shared_ptr<hc::storage::IEntryIndex>& Index, const hc::storage::OperationContext& Context)
                -> std::optional<CFSModel::DirectoryColumns> {
                auto Choice = hc::columns::SelectAutomaticColumnsByPath(Query.policy_, Query.library_, Query.colors_, Path, Query.resolved_);
                if (!Choice) {
                    int Rule = -1;
                    auto Match = hc::columns::SelectAutomaticColumns(Query.policy_, Query.library_, Query.colors_, Path, Index, Context, Query.resolved_, &Rule);
                    if (!Match.HasValue()) return {};
                    Choice = hc::columns::PathColumnSelection{std::move(Match.Value()), Rule};
                }
                const auto Next = changedAutomaticProfile(Choice->profile_, Base, Previous);
                return CFSModel::DirectoryColumns{
                    Next ? std::optional{Bind(*Next)} : std::nullopt,
                    [Self, Model, Generation, Columns = Query.columns_, Colors = Query.colors_, Choice, Changed = bool(Next), Signature = Query.signature_]() {
                        if (!Self || Self->model_ != Model || Generation != Self->automaticColumnsGeneration_
                            || !Self->canSelectAutomaticColumns()) return false;
                        const auto Settings = hc::settings::AppSettings().CommittedObject();
                        if (Settings["columns"].toObject() != Columns
                            || Settings["options"].toObject()["fileColorRules"].toObject() != Colors) return false;
                        if (Choice->profile_ && !Self->automaticColumnsBase_) Self->automaticColumnsBase_ = Self->ColumnProfile();
                        if (!Choice->profile_) Self->automaticColumnsBase_.reset();
                        const bool RuleChanged = Self->automaticColumnRule_ != Choice->rule_;
                        Self->automaticColumnRule_ = Choice->rule_;
                        Self->setProperty("hc.columns.autoError", QVariant{});
                        if (!Changed) {
                            Self->automaticColumnsSignature_ = Signature;
                            Self->automaticColumnsStop_.request_stop();
                            ++Self->automaticColumnsGeneration_;
                            if (RuleChanged) emit Self->sigAutomaticColumnsChanged(false);
                            return false;
                        }
                        Self->captureListingReset(true);
                        Self->publishingDirectoryColumns_ = true;
                        Self->columnSortTimer_.stop();
                        QScopedValueRollback Guard(Self->groupingProjection_, true);
                        Self->view_->beginUpdate();
                        Self->view_->removeColumns();
                        return true;
                    },
                    [Self, Model, Previous, Signature = Query.signature_](const ColumnView& View) {
                        Self->finishDirectoryColumns(Model, Previous, View, Signature);
                    }
                };
            };
        }, Qt::DirectConnection);
}

void CGridView::requestAutomaticColumns()
{
    auto* Model = qobject_cast<CFSModel*>(model_);
    if (!Model || Model->IsLoading() || Model->HasPlaceholder() || Model->IsSearchResults() || !canSelectAutomaticColumns()) return;
    const auto Path = Model->ColumnPolicyPath();
    if (const auto Mounted = hc::wfx::Mounts::Shared().Find(Model->WorkspaceLocation())) {
        // 플러그인이 정한 기본 보기. 다 읽기 전에는 바꾸지 않고, 없으면 보던 열을 그대로 쓴다.
        const auto Info = Mounted->Info();
        if (!Info->ready_ || !Info->view_ || ColumnProfile().id_ == Info->view_->id_) return;
        automaticColumnsStop_.request_stop();
        ++automaticColumnsGeneration_;
        if (!automaticColumnsBase_) automaticColumnsBase_ = ColumnProfile();
        automaticColumnsSignature_.clear();
        automaticColumnRule_ = -1;
        const QScopedValueRollback Guard(applyingAutoColumns_, true);
        if (ApplyColumnProfile(*Info->view_)) emit sigAutomaticColumnsChanged(true);
        return;
    }
    if (Path.startsWith("sftp://") && Model->WorkspaceLocation().kind_ == hc::storage::LocatorKind::Plugin) {
        const QUuid RemoteId("17df1442-93bc-4bff-97fb-bc457af997be");
        if (ColumnProfile().id_ == RemoteId) return;
        automaticColumnsStop_.request_stop();
        ++automaticColumnsGeneration_;
        if (!automaticColumnsBase_) automaticColumnsBase_ = ColumnProfile();
        automaticColumnsSignature_.clear();
        automaticColumnRule_ = -1;
        auto Profile = hc::columns::DefaultProfile();
        Profile.id_ = RemoteId;
        Profile.title_ = tr("원격");
        Profile.columns_.resize(5);
        auto &Permissions = Profile.columns_[2], &Owner = Profile.columns_[3];
        Permissions.id_ = QUuid("ac36a8bd-2f4a-49eb-8141-1f1918b9c529");
        Permissions.fieldId_ = "file.remote.permissions"; Permissions.title_ = tr("권한");
        Owner.id_ = QUuid("7284d36e-7ea1-41b3-bc81-3cfa07666926");
        Owner.fieldId_ = "file.remote.owner"; Owner.title_ = tr("소유자");
        Permissions.alignment_ = Owner.alignment_ = Qt::AlignLeft;
        Profile.columns_[4].title_ = tr("수정한 날짜");
        // 열이 다섯이라 이름이 좁아진다. 날짜의 초와 크기의 소수 둘째 자리는 이름에 자리를 내준다.
        Profile.columns_[1].format_.precision_ = 1;
        Profile.columns_[4].format_.datePattern_ = "yyyy-MM-dd HH:mm";
        // 보던 정렬을 이어 간다. 이 열 세트에 없는 열이면 이름 순이다.
        const auto Before = ColumnProfile();
        QVector<hc::columns::SortDefinition> Sorts;
        for (const auto& Sort : Before.sorts_)
            for (const auto& Old : Before.columns_)
                if (Old.id_ == Sort.columnId_)
                    for (const auto& New : Profile.columns_)
                        if (New.fieldId_ == Old.fieldId_) Sorts.append({New.id_, Sort.order_});
        if (!Sorts.isEmpty()) Profile.sorts_ = Sorts;
        const double Widths[] = {32, 13, 18, 11, 26};
        // 이름을 뺀 열은 내용이 들어갈 만큼만 차지하고 나머지는 이름이 쓴다.
        const char* const Samples[] = {"", "1023.9 MiB", "drwxr-xr-x", "ubuntu", "2026-12-24 11:02"};
        // 이름이 아닌 열은 자기 글꼴과 크기로 그린다.
        auto Font = grid_->font();
        if (!otherColumnFamily_.isEmpty()) Font.setFamily(otherColumnFamily_);
        const QFontMetrics Metrics(fm::style::pixelFontExact(Font, otherColumnPx_, Font.weight()), grid_);
        const QFontMetrics Titles(view_->options().columnFont(), grid_);
        for (int Index = 0; Index < 5; ++Index) {
            auto& Width = Profile.columns_[Index].widths_;
            Width[0] = {hc::view::WidthUnit::Percent, hc::view::WidthMode::Flexible, 100};
            Width[1] = Width[2] = Width[0];
            Width[1].value_ = Width[2].value_ = Index == 0 ? 100 : Widths[Index] * 100 / 68;
            if (Index > 0) {
                const double Pixels = std::max(Metrics.horizontalAdvance(Samples[Index]) + 16, Titles.horizontalAdvance(Profile.columns_[Index].title_) + 26);
                Width[0] = {hc::view::WidthUnit::Pixels, hc::view::WidthMode::Flexible, Pixels, Index == 2 || Index == 3 ? std::optional(Pixels) : std::nullopt};
            }
        }
        const QScopedValueRollback Guard(applyingAutoColumns_, true);
        if (ApplyColumnProfile(Profile)) emit sigAutomaticColumnsChanged(true);
        return;
    }
    auto Query = automaticColumnQuery(*Model, Path, false);
    if (Query->signature_ == automaticColumnsSignature_) return;
    automaticColumnsSignature_ = std::move(Query->signature_);
    automaticColumnsStop_.request_stop(); automaticColumnsStop_ = std::stop_source{};
    const auto Generation = ++automaticColumnsGeneration_;
    using AutoResult = std::pair<hc::storage::Result<std::optional<hc::columns::ColumnProfile>>, int>;
    auto* Watcher = new QFutureWatcher<AutoResult>(this);
    const auto DirectoryGeneration = Model->DirectoryGeneration();
    connect(Watcher, &QFutureWatcher<AutoResult>::finished, this, [this, Watcher, Generation, DirectoryGeneration] {
        const auto [Result, MatchedRule] = Watcher->result(); Watcher->deleteLater();
        auto* Current = qobject_cast<CFSModel*>(model_);
        if (Generation != automaticColumnsGeneration_ || manualColumns_ || !Current || Current->IsLoading() || Current->DirectoryGeneration() != DirectoryGeneration) return;
        if (IsEditing()) { automaticColumnsSignature_.clear(); requestPresentation(); return; }
        if (!Result.HasValue()) { setProperty("hc.columns.autoError", QString::fromStdString(Result.Failure().code_)); return; }
        setProperty("hc.columns.autoError", QVariant{});
        const bool SourceChanged = automaticColumnRule_ != MatchedRule;
        automaticColumnRule_ = MatchedRule;
        const auto& Matched = Result.Value();
        const auto Next = changedAutomaticProfile(Matched, automaticColumnsBase_, ColumnProfile());
        if (Matched && !automaticColumnsBase_) automaticColumnsBase_ = ColumnProfile();
        bool Changed = false;
        if (Next) {
            const QScopedValueRollback Guard(applyingAutoColumns_, true);
            Changed = ApplyColumnProfile(*Next);
        }
        if (!Matched) automaticColumnsBase_.reset();
        if (Changed || SourceChanged) emit sigAutomaticColumnsChanged(Changed);
    });
    const auto Index = Model->DirectoryEntries();
    hc::storage::OperationContext Context; Context.stopToken_ = automaticColumnsStop_.get_token();
    Watcher->setFuture(QtConcurrent::run([Query = std::move(*Query), Path, Index, Context] {
        int MatchedRule = -1;
        auto Result = hc::columns::SelectAutomaticColumns(Query.policy_, Query.library_, Query.colors_, Path, Index, Context, Query.resolved_, &MatchedRule);
        return AutoResult{std::move(Result), MatchedRule};
    }));
}
