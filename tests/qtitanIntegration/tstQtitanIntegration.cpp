#include "qtitanRegression.hpp"
#include <QPainter>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QStyleFactory>
#include <QStyledItemDelegate>
#include <QtnCommonStyle.h>
#include <QtnCommonStylePrivate.h>
#include <QtnStyleOption.h>
#include "qtitanGroupingRegression.hpp"

class RecordPainter final : public Qtitan::GridRecordPainter
{
public:
    void paintBackground(QPainter& Painter, const Record& RecordValue, QWidget*) override
    {
        sawUnexpectedLines_ |= RecordValue.lines.isEmpty() == includeLines_;
        ++backgrounds_;
        Painter.fillRect(RecordValue.rect, QColor(17, 193, 97));
    }
    void paintOverlay(QPainter& Painter, const Record& RecordValue, QWidget*) override
    {
        ++overlays_;
        Painter.fillRect(QRect(RecordValue.rect.topLeft(), QSize(4, 4)), QColor(231, 23, 151));
    }
    bool needsRecordLines() const override { return includeLines_; }
    bool includeLines_ = true;
    bool sawUnexpectedLines_ = false;
    int backgrounds_ = 0;
    int overlays_ = 0;
};

class QtitanIntegration final : public QObject
{
    Q_OBJECT
private slots:
    void delegatePaintOptionAfterSort()
    {
        struct Probe final : QStyledItemDelegate
        {
            Qtitan::GridTableView* view_ = nullptr;
            mutable int matched_ = 0;
            mutable int reordered_ = 0;
            mutable int mismatches_ = 0;
            bool compareOptions_ = false;
            mutable QHash<QModelIndex, QStyleOptionViewItem> options_;
            void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
            {
                const auto* Cell = qstyleoption_cast<const Qtitan::GridEditorStyleOption*>(&Option);
                const auto Source = Index.data(Qtitan::QueryIndexRole).value<QModelIndex>();
                const auto Expected = view_->getRow(Source);
                if (!Cell || !Expected.isValid() || Cell->viewRowIndex != Expected.rowIndex())
                    ++mismatches_;
                else
                {
                    ++matched_;
                    if (Expected.rowIndex() != Source.row()) ++reordered_;
                }
                if (!compareOptions_)
                    options_.insert(Source, Option);
                else
                {
                    const auto It = options_.constFind(Source);
                    if (It == options_.cend() || It->rect != Option.rect || It->state != Option.state ||
                        It->font != Option.font || It->palette != Option.palette ||
                        It->displayAlignment != Option.displayAlignment || It->text != Option.text)
                        ++mismatches_;
                }
                QStyledItemDelegate::paint(Painter, Option, Index);
            }
        } Delegate;
        hc::tests::GridCountingModel Model(40);
        RecordPainter Record;
        Qtitan::Grid Grid;
        auto* View = hc::tests::SetupGrid(Grid, Model);
        Delegate.view_ = View;
        View->setFileManagerMode(true);
        View->setRecordPainter(&Record);
        auto* Column = static_cast<Qtitan::GridTableColumn*>(View->getColumnByModelColumn(0));
        Column->dataBinding()->setSortRole(Qt::UserRole);
        Column->setSortOrder(Qtitan::SortAscending);
        Column->setEditorType(Qtitan::GridEditor::DelegateAdapter);
        auto* Repository = static_cast<Qtitan::GridDelegateAdapterEditorRepository*>(Column->editorRepository());
        Repository->setDelegate(&Delegate);
        View->setFocusedRowIndex(4);
        View->selectRow(4);
        Grid.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Grid));
        const auto Compare = [&] {
            Delegate.compareOptions_ = false;
            Delegate.options_.clear();
            Repository->setReuseCellPaintOption(false);
            const QImage Before = Grid.viewport()->grab().toImage();
            QVERIFY(!Before.isNull());
            Delegate.matched_ = Delegate.reordered_ = 0;
            Delegate.compareOptions_ = true;
            Repository->setReuseCellPaintOption(true);
            const QImage After = Grid.viewport()->grab().toImage();
            QCOMPARE(Delegate.mismatches_, 0);
            QVERIFY(Delegate.matched_ > 0);
            QVERIFY(Delegate.reordered_ > 0);
            QCOMPARE(After, Before);
            Delegate.compareOptions_ = false;
        };
        Compare();
        auto* Group = static_cast<Qtitan::GridTableColumn*>(View->getColumnByModelColumn(1));
        Group->setGroupIndex(0);
        View->expandAll();
        Compare();
        View->setRecordPainter(nullptr);
    }
    void shadeReplacement()
    {
        const QColor From(17, 23, 31), To(10, 14, 19);
        for (const auto Format : {QImage::Format_ARGB32, QImage::Format_ARGB32_Premultiplied,
                                  QImage::Format_RGB32, QImage::Format_RGBA8888})
        for (const int Width : {1, 3, 4, 5, 11, 16, 33})
        {
            const int Stride = Width * 4 + 12;
            QByteArray Bytes(Stride * 4, char(0x72));
            QImage Actual(reinterpret_cast<uchar*>(Bytes.data()), Width, 4, Stride, Format);
            for (int Y = 0; Y < Actual.height(); ++Y)
                for (int X = 0; X < Width; ++X)
                {
                    const int Alpha = std::array<int, 4>{0, 64, 127, 255}[(X + Y) % 4];
                    Actual.setPixel(X, Y, qRgba(17, 23, (X + Y) % 3 ? 31 : 32, Alpha));
                }
            QImage Expected = Actual.copy();
            for (int Y = 0; Y < Expected.height(); ++Y)
                for (int X = 0; X < Width; ++X)
                {
                    const QRgb Pixel = Expected.pixel(X, Y);
                    if (qAlpha(Pixel) && (Pixel & 0xffffff) == (From.rgb() & 0xffffff))
                        Expected.setPixel(X, Y, qRgba(To.red(), To.green(), To.blue(), qAlpha(Pixel)));
                }
            Qtitan::qtn_set_shadecolor(Actual, To, From);
            QCOMPARE(Actual, Expected);
            for (int Y = 0; Y < Actual.height(); ++Y)
                QCOMPARE(Bytes.mid(Y * Stride + Width * 4, 12), QByteArray(12, char(0x72)));
        }
    }
    void roleCacheAtCapacity()
    {
        hc::tests::GridCountingModel Model(4097);
        Qtitan::Grid Grid;
        auto* Controller = hc::tests::SetupGrid(Grid, Model)->modelController();
        Controller->setPartialDataUpdatesEnabled(true);
        Controller->beginUpdate();
        Controller->clearRoleCache();
        const auto Read = [&](int Row, int Role) {
            QModelRoleData Roles[] = {QModelRoleData(Role)};
            Qtitan::GridModelDataBinding::ModelRoleData Span(Roles);
            return Controller->getModelMultiValue(Model.index(Row, 0), Span);
        };
        for (int Row = 0; Row < 4096; ++Row)
            QVERIFY(Read(Row, Qt::ForegroundRole));
        QVERIFY(Read(17, Qt::FontRole));
        const int AtCapacity = Model.multiReads_;
        QVERIFY(Read(80, Qt::ForegroundRole));
        QCOMPARE(Model.multiReads_, AtCapacity);
        Model.Touch(17, 17);
        QVERIFY(Read(17, Qt::FontRole));
        QCOMPARE(Model.multiReads_, AtCapacity);
        QVERIFY(Read(17, Qt::ForegroundRole));
        QCOMPARE(Model.multiReads_, AtCapacity + 1);
        QVERIFY(Read(4096, Qt::ForegroundRole));
        Model.Touch(0, 4096);
        QVERIFY(Read(4096, Qt::ForegroundRole));
        QCOMPARE(Model.multiReads_, AtCapacity + 3);
        Controller->endUpdate();
    }
    void externalFocusDuringCursorMove()
    {
        hc::tests::GridCountingModel Model(24);
        QWidget Window;
        QVBoxLayout Layout(&Window);
        QLineEdit Search;
        Qtitan::Grid Grid;
        Layout.addWidget(&Search);
        Layout.addWidget(&Grid);
        auto* View = hc::tests::SetupGrid(Grid, Model);
        View->setFileManagerMode(true);
        View->setFocusedRowIndex(1);
        connect(&Search, &QLineEdit::textChanged, &Window, [View] {
            View->setFocusedRowIndex(7);
        });
        Window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Window));
        Search.setFocus();
        QTRY_VERIFY(Search.hasFocus());
        QTest::keyClicks(&Search, "query");
        QCOMPARE(Search.text(), QString("query"));
        QVERIFY(Search.hasFocus());
        QCOMPARE(View->focusedRowIndex(), 7);
        Model.Touch(0, 23);
        QCoreApplication::processEvents();
        QVERIFY(Search.hasFocus());
        QLineEdit Rename(Grid.viewport());
        Rename.setGeometry(30, 90, 160, 24);
        Rename.show();
        connect(&Rename, &QLineEdit::textChanged, &Window, [View] {
            View->setFocusedRowIndex(12);
        });
        Rename.setFocus();
        QTRY_VERIFY(Rename.hasFocus());
        QTest::keyClicks(&Rename, "edit");
        QCOMPARE(Rename.text(), QString("edit"));
        QVERIFY(Rename.hasFocus());
        Grid.viewport()->setFocus();
        QTest::keyClick(Grid.viewport(), Qt::Key_Down);
        QCOMPARE(View->focusedRowIndex(), 13);
    }
    void compactStyledHeaders()
    {
        class HeaderStyle final : public Qtitan::CommonStyle
        {
        public:
            HeaderStyle() : Qtitan::CommonStyle(QStyleFactory::create("Fusion")) {}
            void drawPrimitive(QStyle::PrimitiveElement Element, const QStyleOption* Option,
                QPainter* Painter, const QWidget* Widget = nullptr) const override
            {
                if (Element == QStyle::PE_IndicatorHeaderArrow)
                {
                    ++arrows_;
                    direction_ = qstyleoption_cast<const QStyleOptionHeader*>(Option)->sortIndicator;
                    arrowRect_ = Option->rect;
                }
                Qtitan::CommonStyle::drawPrimitive(Element, Option, Painter, Widget);
            }
            mutable int arrows_ = 0;
            mutable QStyleOptionHeader::SortIndicator direction_ = QStyleOptionHeader::None;
            mutable QRect arrowRect_;
            mutable QRect requestedArrowRect_;
            QRect subElementRect(QStyle::SubElement Element, const QStyleOption* Option,
                const QWidget* Widget = nullptr) const override
            {
                const QRect Rect = Qtitan::CommonStyle::subElementRect(Element, Option, Widget);
                if (Element == QStyle::SE_HeaderArrow)
                    requestedArrowRect_ = Rect;
                return Rect;
            }
        } Style;
        QWidget Widget;
        Widget.setStyle(&Style);
        QFont Font = Widget.font();
        Font.setPixelSize(14);
        Qtitan::GridHeaderStyleOption Option;
        Option.initFrom(&Widget);
        Option.font = Font;
        Option.fontMetrics = QFontMetrics(Font);
        Option.rect = QRect(0, 0, 240, 22);
        Option.text = "Header text";
        Option.textAlignment = Qt::AlignLeft | Qt::AlignVCenter;
        Option.sortIndicatorStyled = true;
        const auto TextRect = [&] {
            return Style.subControlRect(QStyle::ComplexControl(Qtitan::CommonStyle::CC_GridHeaderSection),
                &Option, QStyle::SubControl(Qtitan::CommonStyle::SC_GridHeaderText), &Widget);
        };
        const QRect Plain = TextRect();
        QVERIFY(Plain.height() >= Option.fontMetrics.height());
        Option.captionIndent = 8;
        QCOMPARE(TextRect().left(), Plain.left() + 8);
        QImage Image(Option.rect.size(), QImage::Format_ARGB32_Premultiplied);
        Image.fill(Qt::transparent);
        QPainter Painter(&Image);
        for (const auto LayoutDirection : {Qt::LeftToRight, Qt::RightToLeft})
        for (const auto Direction : {QStyleOptionHeader::SortUp, QStyleOptionHeader::SortDown})
        {
            Option.direction = LayoutDirection;
            Option.sortIndicator = Direction;
            const int Before = Style.arrows_;
            Style.drawComplexControl(QStyle::ComplexControl(Qtitan::CommonStyle::CC_GridHeaderSection),
                &Option, &Painter, &Widget);
            QCOMPARE(Style.arrows_, Before + 1);
            QCOMPARE(Style.direction_, Direction == QStyleOptionHeader::SortUp ?
                QStyleOptionHeader::SortDown : QStyleOptionHeader::SortUp);
            QCOMPARE(Style.arrowRect_, Style.requestedArrowRect_);
            QVERIFY(TextRect().width() < Plain.width() - 8);
        }
    }
    void independentGrouping() { hc::tests::GridIndependentGroupingRegression(); }
    void fileManager() { hc::tests::GridFileManagerRegression(); }
    void cacheAndSort() { hc::tests::GridCacheAndSortRegression(); }
    void partialDataUpdates() { hc::tests::GridPartialDataUpdatesRegression(); }
    void uniformScroll() { hc::tests::GridUniformScrollRegression(); }
    void recordPainterWithFileManager()
    {
        hc::tests::GridCountingModel Model(10);
        RecordPainter Painter;
        Qtitan::Grid Grid;
        auto* View = hc::tests::SetupGrid(Grid, Model);
        View->setFileManagerMode(true);
        View->setFocusedRowIndex(2);
        View->selectRow(2);
        View->setCutRows({2});
        View->setRecordPainter(&Painter);
        Grid.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Grid));
        const QImage Image = Grid.viewport()->grab().toImage();
        QVERIFY(Painter.backgrounds_ > 0);
        QCOMPARE(Painter.backgrounds_, Painter.overlays_);
        int BackgroundPixels = 0;
        int OverlayPixels = 0;
        for (int Y = 0; Y < Image.height(); ++Y)
            for (int X = 0; X < Image.width(); ++X)
            {
                const QColor Color = Image.pixelColor(X, Y);
                BackgroundPixels += Color == QColor(17, 193, 97);
                OverlayPixels += Color == QColor(231, 23, 151);
            }
        QVERIFY(BackgroundPixels > 1000);
        QVERIFY(OverlayPixels > 0);
        QVERIFY(!Painter.sawUnexpectedLines_);
        Painter.includeLines_ = false;
        const int Before = Painter.backgrounds_;
        const auto WithoutLines = Grid.viewport()->grab().toImage();
        QVERIFY(Painter.backgrounds_ > Before);
        QVERIFY(!Painter.sawUnexpectedLines_);
        QCOMPARE(WithoutLines, Image);
        // The selected cells must not repaint the HC cursor/mark background over Q3.
        int SelectedCells = 0;
        const qreal Dpr = Image.devicePixelRatio();
        for (const auto& Hit : Grid.hitInfoAll())
        {
            if (Hit.info() != Qtitan::GridHitInfo::Cell || Hit.row().rowIndex() != 2)
                continue;
            const QRect Interior = Hit.rect().adjusted(2, 2, -2, -2);
            int CellPixels = 0;
            int RecordPixels = 0;
            for (int Y = qRound(Interior.top() * Dpr); Y < qRound(Interior.bottom() * Dpr); ++Y)
                for (int X = qRound(Interior.left() * Dpr); X < qRound(Interior.right() * Dpr); ++X)
                {
                    ++CellPixels;
                    RecordPixels += Image.pixelColor(X, Y) == QColor(17, 193, 97);
                }
            // Text/icon antialiasing can touch any single sample; inspect the cell area.
            QVERIFY(CellPixels > 0);
            QVERIFY(RecordPixels > CellPixels / 2);
            ++SelectedCells;
        }
        QCOMPARE(SelectedCells, 3);

        QVERIFY(View->isRowCut(2));
        QVERIFY(View->selection()->selectedRowIndexes().contains(Model.index(2, 0)));
        View->setRecordPainter(nullptr);
    }
};

QTEST_MAIN(QtitanIntegration)
#include "tstQtitanIntegration.moc"
