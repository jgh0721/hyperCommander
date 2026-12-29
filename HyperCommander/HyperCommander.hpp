#pragma once

#include <QtWidgets/QDialog>
#include <memory>

#include "cmnConcurrent.hpp"


#include "cmnTypeDefs_Name.hpp"

class QMainUI;
namespace hc::workspace { class TaskbarMenu; }
class QSHChangeNotify;
namespace hc::settings { class SingleInstance; class OpenReceiver; }
namespace hc::rules { class BackgroundController; }
namespace hc::ui { class InputIndicatorSettings; }

class HyperCommanderApp : public QApplication
{
    Q_OBJECT
public:
    HyperCommanderApp( int& argc, char** argv );
    ~HyperCommanderApp() override;

    bool notify(QObject* Receiver,QEvent* Event) override;
    bool ShouldRun() const { return shouldRun_; }
    int StartupExitCode() const { return startupExitCode_; }


private:

    Q_INVOKABLE void                    initialize();

    QMainUI* showMain();
    hc::workspace::TaskbarMenu* taskbar_ = nullptr;
    hc::rules::BackgroundController* background_ = nullptr;
    hc::settings::SingleInstance* singleInstance_ = nullptr;
    std::unique_ptr<hc::settings::OpenReceiver> openReceiver_;
    std::unique_ptr<hc::ui::InputIndicatorSettings> inputIndicator_;
    bool shouldRun_ = true;
    int startupExitCode_ = 0;
};
