#pragma once

#include "commonLibs/system/processInfo.hpp"
#include "commonLibs/system/processSnapshot.hpp"

#include <QObject>
#include <QTimer>
#include <QVector>

class QLabel;
class QBoxLayout;
class QVBoxLayout;
class QFormLayout;
class QTabWidget;
class QTreeWidget;
class QWidget;

namespace hc::ui {

void AddProcessSecurityRows( QFormLayout* Form, hc::system::ProcessKey Key );

class ProcessInspectionTabs final : public QObject
{
public:
    explicit ProcessInspectionTabs( QTabWidget* Tabs );
    void SetProcess( std::optional<hc::system::ProcessKey> Key, int BasePriority = 0, const hc::system::ProcessSample* Sample = nullptr );
    void SetVisible( bool Visible );

private:
    bool eventFilter( QObject* Watched, QEvent* Event ) override;
    void activate();
    void refresh();
    void showPerformance( const hc::system::ProcessPerformance& Value );
    void showObjects( QTreeWidget* Tree, const hc::system::ProcessObjects& Value );

    QTabWidget* tabs_;
    QBoxLayout* columns_;
    QVBoxLayout* cpuColumn_;
    QVBoxLayout* ioColumn_;
    QVector<QFormLayout*> groups_;
    QVector<QLabel*> fields_;
    QWidget* handlesPage_;
    QWidget* modulesPage_;
    QTreeWidget* handles_;
    QTreeWidget* modules_;
    QLabel* status_;
    QWidget* performancePage_;
    QTimer timer_;
    std::optional<hc::system::ProcessKey> key_;
    hc::system::ProcessPerformance previous_;
    hc::system::ProcessPerformance sampled_;
    quint64 generation_ = 0;
    int basePriority_ = 0;
    bool busy_ = false;
};

} // namespace hc::ui
