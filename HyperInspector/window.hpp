#pragma once
#include <QMainWindow>

namespace hc::inspector
{
    class Window final : public QMainWindow
    {
    public:
        explicit Window(QWidget* Parent=nullptr);
        ~Window() override;
        bool Listen();
    private:
        class Impl;
        std::unique_ptr<Impl> impl_;
    };
}
