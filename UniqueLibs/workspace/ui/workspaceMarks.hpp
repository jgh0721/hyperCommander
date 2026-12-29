#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QColor>
#include <QIcon>
#include <QRectF>
#include <QString>

class QPainter;
class QWidget;

namespace hc::ui::workspace {
// 시안의 16 px 선 그림. waterColorStyle 의 메뉴 그림에 없는 것이 많아 이 라이브러리가 따로 갖는다.
enum class Mark {
    Workspace, SplitRight, SplitDown, Folder, Branch, Terminal, Document, Image, Music, Video, Server, Link, List, Bolt,
    Warn, Error, Info, Pen, Copies, Plus, Back, Gear, History, Search, Down, Grid, Grip, Close, Target, Window, Detach, Merge, Gather, Right, Book
};
// 글자와 같은 역할 색으로만 칠한다. 테마를 바꾸면 다음에 그릴 때 따라간다.
enum class Ink { Text, Muted, Faint, Accent, Link, Warn, Danger };

QColor InkColor(Ink Which, const QWidget* On);
void   PaintMark(QPainter* Painter, Mark Which, const QRectF& Area, const QColor& Color, const QWidget* On);
Mark   MarkOf(const QString& IconName);        // 워크스페이스 그림 이름의 선 그림
QIcon  MarkIcon(Mark Which, const QWidget* On = nullptr, Ink Color = Ink::Text);

// 단축키 칩(시안 .kbd): 높이 20, 한 글자면 정사각형.
QSizeF KeySize(const QString& Keys, const QFont& Base);
void   PaintKey(QPainter* Painter, const QRectF& Area, const QString& Keys, const QWidget* On);
// '지금' 표시(시안 .badge): 높이 16.
QSizeF NowSize(const QString& Text, const QFont& Base);
void   PaintNow(QPainter* Painter, const QRectF& Area, const QString& Text, bool OnSelection, const QWidget* On);

QString OtherText();
QSizeF  OtherSize(const QFont& Base, bool Icon = true);
void    PaintOther(QPainter* Painter, const QRectF& Area, bool OnSelection, const QWidget* On, bool Icon = true);

// 카드 · 줄 · 단추에 하나만 보이는 표시. 그림 12 px, 간격 4, 글.
struct BadgeLook { Mark mark_ = Mark::Info; Ink ink_ = Ink::Link; };
BadgeLook LookOf(Badge Which);
QString   BadgeText(const Entry& Value);          // badgeText_ 가 비어 있으면 뜻만 적는다
qreal     BadgeWidth(const QString& Text, const QFont& Base);
void      PaintBadge(QPainter* Painter, const QPointF& At, qreal Height, Badge Which, const QString& Text, qreal Room, const QWidget* On);
}
