#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/core/gitProgram.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QObject>

/// HyperCommander 전용 Git. PC에 Git이 없을 때 사용자가 고르면 공식 배포처에서 받아 전용 폴더에 푼다.
/// 제품에 넣지 않는 이유와 방식은 uvDownloader.hpp 와 같다: 버전과 SHA-256을 여기에 고정하고, 같을 때만 푼다.
namespace hc::git
{
    struct RuntimePart
    {
        const char*         name_;                  // 화면에 보일 이름
        const char*         version_;
        const char*         fileName_;
        const char*         url_;
        qint64              bytes_;
        const char*         sha256_;
    };
    enum class Part { Git, Lfs };
    [[nodiscard]] const RuntimePart& PartInfo( Part Which );
    /// 풀었을 때 쓰는 용량. 화면에 "약 135 MB 사용"으로 보인다.
    [[nodiscard]] qint64 InstalledBytes();

    /// 지금 제품이 쓰는 버전으로 풀린 것. 없거나 모자라면 빈 값. 프로세스를 띄우지 않는다.
    struct RuntimeFiles { QString git_, lfs_; };
    [[nodiscard]] RuntimeFiles InstalledRuntime();
    [[nodiscard]] QString RuntimeFolder();

    enum class RuntimeState { Idle, Downloading, Verifying, Unpacking, Ready, Failed };
    enum class RuntimeError { None, Network, Mismatch, Disk, WrongFile, Cancelled };

    /// 여러 화면이 같은 진행을 보이도록 프로세스에 하나만 있다. 여러 프로세스가 함께 누르면 한쪽만 받고 다른 쪽은 기다린다.
    class RuntimeInstaller final : public QObject
    {
        Q_OBJECT
    public:
        static RuntimeInstaller& Shared();

        /// Parts 가운데 없는 것만 받는다. 이미 도는 중이면 거기에 합친다.
        void                Install( const QList<Part>& Parts );
        /// 다른 PC에서 받은 ZIP. 파일 이름이 아니라 SHA-256으로 어느 것인지 가린다.
        void                InstallFiles( const QStringList& Files );
        void                Cancel();
        /// 쓰는 중이 아닌 전용 Git을 지운다. 실패하면 이유를 돌려준다.
        [[nodiscard]] QString Remove();

        [[nodiscard]] RuntimeState  State() const;
        [[nodiscard]] RuntimeError  Error() const;
        [[nodiscard]] QString       ErrorText() const;
        [[nodiscard]] std::optional<Part> CurrentPart() const;
        [[nodiscard]] QList<Part>   Parts() const;          // 이번에 받는 것
        [[nodiscard]] QList<Part>   Finished() const;
        [[nodiscard]] qint64        Received() const;       // 모두 합친 값
        [[nodiscard]] qint64        Total() const;
        [[nodiscard]] qint64        PartReceived() const;
    signals:
        void                sigChanged();
        void                sigReady();             // 이때 ForgetProgram() 이 이미 불렸다
    private:
        RuntimeInstaller();
        ~RuntimeInstaller() override;
        struct Private;
        std::unique_ptr<Private> d_;
    };
}
