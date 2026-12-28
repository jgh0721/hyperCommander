#pragma once

/// 고유 라이브러리
#include "managerSample.hpp"
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/workspace/ui/panelDestination.hpp"
#include "UniqueLibs/workspace/ui/panelHead.hpp"
#include "UniqueLibs/workspace/ui/tabDropOverlay.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/PanelTabStrip.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLineEdit>
#include <QPainter>
#include <QRadioButton>
#include <QTabBar>
#include <QWidgetAction>
#include <QtTest>

using namespace hc::tests::workspace;
using hc::workspace::PanelLayout;
using hc::workspace::Edge;
using fm::style::ThemeManager;

namespace {
QList<Entry> Sample()
{
    auto Values = FiveEntries();
    Values[0].current_ = false;
    Values[0].panels_[0].active_ = 1;
    Values[2].panels_[0].tabs_.append(Values[2].panels_[2].tabs_.takeLast());
    Values[3].panels_[0].name_.clear();
    Values[3].panels_[1].name_.clear();
    Values[3].panels_[0].tabs_[0].title_ = "docs";
    Values[3].panels_[1].tabs_[0].title_ = "사용 안내.md";
    Values[4].current_ = true;
    Values[4].panels_[1].target_ = true;
    return Values;
}

bool Shot(QWidget* Widget, const QString& Board, QRect Crop, bool Dark, const QString& Name = {})
{
    const auto Dir = qEnvironmentVariable("HC_WORKSPACE_SHOTS");
    if (Dir.isEmpty()) return true;
    QCoreApplication::processEvents();
    const auto Picture = Widget->grab();
    const auto Base = QString("panel-%1-%2-%3").arg(Name.isEmpty() ? Board : Name, Dark ? "dark" : "light").arg(qRound(Picture.devicePixelRatio() * 100));
    if (!Picture.save(QDir(Dir).filePath(Base + ".png"))) return false;
    qInfo() << Base << Picture.deviceIndependentSize();
    const auto Path = qEnvironmentVariable("HC_WORKSPACE_BOARDS");
    if (Path.isEmpty()) return true;
    const QImage Source(QDir(Path).filePath(Board + ".png"));
    if (Source.isNull()) return false;
    const auto Logical = Picture.deviceIndependentSize().toSize();
    QImage Both(Crop.width() + 16 + Logical.width(), qMax(Crop.height(), Logical.height()), QImage::Format_RGB32);
    Both.fill(Widget->palette().window().color());
    QPainter Paint(&Both);
    Paint.setRenderHint(QPainter::SmoothPixmapTransform);
    Paint.drawImage(0, 0, Source.copy(Crop));
    Paint.drawPixmap(Crop.width() + 16, 0, Picture);
    Paint.end();
    return Both.save(QDir(Dir).filePath("cmp-" + Base + ".png"));
}
}
