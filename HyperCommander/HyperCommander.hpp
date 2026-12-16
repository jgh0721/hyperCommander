#pragma once

#include <QtWidgets/QDialog>

#include "cmnConcurrent.hpp"


#include "cmnTypeDefs_Name.hpp"

class QMainUI;
class QSHChangeNotify;
namespace hc::settings { class SingleInstance; }
namespace hc::rules { class BackgroundController; }

class HyperCommanderApp : public QApplication
{
    Q_OBJECT
public:
    HyperCommanderApp( int& argc, char** argv );

    bool notify(QObject* Receiver,QEvent* Event) override;
    bool ShouldRun() const { return shouldRun_; }
    int StartupExitCode() const { return startupExitCode_; }


private:

    Q_INVOKABLE void                    initialize();

    void showMain();
    QMainUI* mainUI = nullptr;
    hc::rules::BackgroundController* background_ = nullptr;
    hc::settings::SingleInstance* singleInstance_ = nullptr;
    bool shouldRun_ = true;
    int startupExitCode_ = 0;
};
