#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "bookPages.hpp"
#include <fmstyle/ThemeManager.h>

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/FlowLayout.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QBoxLayout>
#include <QCache>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QTimer>
#include <functional>

class QTableWidget;
namespace hc::books::ui
{

    using T = fm::style::Token;
    using Button = fm::ui::Button;
    using Menu = fm::ui::Menu;
    using Flow = fm::ui::FlowLayout;
    using Handler = std::function<void()>;

    QColor color( T Token );
    QColor alpha( QColor Value, int Opacity );
    QColor coverColor( const Work& Book );
    QColor ledge( bool Edge = false );
    QColor gold();
    QFont face( int Pixels = 15, bool Bold = false );
    QPixmap symbol( const QString& Name, T Tone = T::Fg2, int Size = 16 );
    void themed( QObject* Owner, Handler Apply );
    void setSymbol( QLabel* Label, QString Name, T Tone, int Size = 16 );
    void setupTable( QTableWidget* Table, bool Suggestion = false );
    void paragraph( QLabel* Label, int Height );
    void background( QWidget* Widget, T Token );
    QLabel* label( const QString& Text, int Size = 15, T Tone = T::Fg, bool Bold = false );
    Button* button( const QString& Text, Handler Run, Button::Role Role = Button::Normal, const QString& Icon = {} );
    bool focusWithin( const QWidget* Group );
    void setBookVisible( QWidget* Widget, bool Visible, QWidget* Fallback );
    void trackPopup( QWidget* Source, QWidget* Popup );
    Menu* popup( QWidget* Parent, int Width = 216 );
    Button* dropdown( const QString& Title, bool Shelf = false );
    QHBoxLayout* row( int Gap = 8, QWidget* Parent = nullptr );
    QVBoxLayout* column( int Gap = 8, QWidget* Parent = nullptr );
    QScrollArea* makeScrollArea( QWidget* Content );
    void clear( QLayout* Layout );
    void line( QPainter& Painter, const QRect& Rect, const QString& Text, T Tone = T::Fg, int Size = 15, bool Bold = false,
               int Align = Qt::AlignLeft );
    void progress( QPainter& Painter, const QRect& Rect, double Value );
    QString kindName( Kind Value );
    QString kindSymbol( Kind Type );
    QString kindKey( Kind Value );
    QString sizeText( qint64 Bytes );
    QString dateText( qint64 Ms, bool Year = false );
    QString number( const Volume& Part );
    int current( const Work& Book, const QString& Id = {} );
    int completed( const Work& Book );
    double fraction( const Volume& Part );
    double progressOf( const Work& Book );
    QString percent( const Volume& Part );
    QString caption( const Work& Book, const Volume& Part, bool Grouped );
    QString resume( const Work& Book, const Volume& Part );
    QStringList filterKeys();
    QString filterText( const QString& Key, const QString& Value );
    QString chip( const Query& Value, const QString& Key );
    QStringList conditions( const Query& Value );

    class Covers
    {
      public:
        explicit Covers( BookPage* Owner );
        void Put( const QString& Key, const QImage& Image );
        void Paint( QPainter& Painter, const QRect& Rect, const Work& Book, const Volume& Part, bool Stack = false,
                    bool Chosen = false, bool Marks = false, bool ShowNumber = false );
        void Reset();
        QColor Spine( const Work& Book );
        QPixmap DragCover( const Work& Book, int Index, qreal Scale );

      private:
        void request( const QString& Key, QSize Pixels );
        QCache<QString, QPixmap> scaled_{ 16384 };
        QHash<QString, QColor> shades_;
        BookPage* owner_;
        QCache<QString, QPixmap> images_{ 51200 };
        QHash<QString, QSize> pending_, received_;
        QSet<QString> failed_;
    };

    // 화면을 스크롤할 때 보이는 표지만 그려야 원격 책장 전체를 읽지 않는다.
    class CoverWidget final : public QAbstractButton
    {
      public:
        CoverWidget( Covers* Cache, const Work& Book, int Index, QSize Size, bool Stack = false, bool Current = false,
                     bool Marks = false );

      protected:
        void paintEvent( QPaintEvent* ) override;

      private:
        Covers* cache_;
        Work book_;
        int index_;
        bool stack_, current_, marks_;
    };

    void toast( BookPage* Page, const QString& Message, Handler Undo );
    void shelfName( BookPage* Page, const Shelf& Value, const QString& WorkId = {} );
    void removeShelf( BookPage* Page, const Shelf& Value, Handler After );
    QDialog* saveShelf( BookPage* Page, const Listing& Value, Covers* Cache );
    void seriesFix( BookPage* Page, const Work& Book );
    void bookMenu( BookPage* Page, const Work& Book, int Index, const QList<Shelf>& Shelves, QPoint At, bool Grouped );
    Menu* putMenu( BookPage* Page, const Work& Book, const QList<Shelf>& Shelves, Menu* Parent = nullptr );
    void membership( BookPage* Page, Shelf Value, const QString& Id, bool Add );
    QWidget* startPage( ShelfPage* Page, const QList<FolderSuggestion>& Folders );
}
