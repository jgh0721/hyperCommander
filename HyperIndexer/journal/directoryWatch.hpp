#pragma once
#include <QStringList>
#include <QtCore/qt_windows.h>
#include <array>

namespace hc::index
{
    // UNC is excluded by the caller. Keep one outstanding read across each rebuild.
    // 변경 기록을 비대기로 읽는 볼륨에서는 깨우기 신호로도 쓴다(IndexCatalog). 알림의 경로는 제외 판정에만 쓰고 색인에 넣지 않는다.
    class DirectoryWatch
    {
    public:
        // Within이 있으면 Root(볼륨 루트 등) 아래에서 그 폴더 안의 알림만 센다. 하위 폴더 자체에 핸들을 두면 그 상위 폴더의
        // 이름을 바꿀 수 없게 되므로(실측), 하위 폴더 루트는 볼륨 루트를 감시하고 Within으로 거른다.
        DirectoryWatch(const QString& Root, QStringList Excluded, QString Within = {});
        ~DirectoryWatch();
        DirectoryWatch(const DirectoryWatch&) = delete;
        // 읽기가 끝나면(알림·버퍼 넘침·볼륨 분리 등) 신호를 받는 수동 재설정 이벤트. Changed()가 다시 걸며 내린다.
        HANDLE Event() const { return read_.hEvent; }
        // 끝난 읽기를 처리하고 다시 건다. 제외되지 않은 알림, 버퍼 넘침, 읽기 실패면 참.
        bool Changed();
        bool Active() const { return active_; }
    private:
        bool begin();
        QString root_, within_;
        QStringList excluded_;
        HANDLE directory_ = INVALID_HANDLE_VALUE;
        OVERLAPPED read_{};
        alignas(8) std::array<char, 32768> data_{};
        bool active_ = false;
    };
}
