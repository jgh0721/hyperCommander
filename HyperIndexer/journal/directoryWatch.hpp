#pragma once
#include <QStringList>
#include <QtCore/qt_windows.h>
#include <array>

namespace hc::index
{
    // UNC is excluded by the caller. Keep one outstanding read across each rebuild.
    class DirectoryWatch
    {
    public:
        DirectoryWatch(const QString& Root, QStringList Excluded);
        ~DirectoryWatch();
        DirectoryWatch(const DirectoryWatch&) = delete;
        bool Changed();
        bool Active() const { return active_; }
    private:
        bool begin();
        QString root_;
        QStringList excluded_;
        HANDLE directory_ = INVALID_HANDLE_VALUE;
        OVERLAPPED read_{};
        alignas(8) std::array<char, 32768> data_{};
        bool active_ = false;
    };
}
