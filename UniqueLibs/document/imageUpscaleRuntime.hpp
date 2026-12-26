#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QFuture>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <memory>

class QLockFile;
class QFile;
class QNetworkAccessManager;
class QNetworkReply;
namespace hc::document
{
    // 모델 원본 또는 Microsoft 가 올린 꾸러미( ZIP ) 안의 파일 하나. 올라간 꾸러미는 바뀌지 않으므로 압축된 바이트의 자리를 적어 두고 그 부분만 받는다.
    struct ImageUpscaleRuntimeFile
    {
        QString name_;
        QUrl url_;
        qint64 offset_ = 0, packed_ = 0, size_ = 0; // 압축된 바이트의 시작과 길이, 푼 파일의 길이
        QByteArray sha256_;                         // 푼 파일. 소문자 16진수
        bool direct_ = false;                       // 압축하지 않은 큰 파일은 디스크에 바로 이어 쓴다.
    };
    // waifu2x 가 쓰는 ONNX Runtime 과 DirectML, 그리고 그 둘이 쓰는 Visual C++ 런타임을 처음 실행할 때 뒤에서 받아 사용자 폴더에 둔다.
    // 제품에 넣지 않는 까닭: 이미 나간 업데이터는 제품 인증서로 서명한 파일만 받아들여, 넣으려면 Microsoft 의 서명을 바꿔야 한다.
    // 꾸러미를 통째로 받으면 218 MB 지만 쓰는 부분은 16 MB 다.
    //
    // HyperCommander, 뷰어, HyperEditor 가 저마다 하나씩 가진다. 잠금 파일을 얻은 하나만 받고 나머지는 끝나기를 기다린다.
    class ImageUpscaleRuntime final : public QObject
    {
        Q_OBJECT
    public:
        enum class State { Missing, Downloading, Ready, Failed };
        // 화면 스레드에서만 부른다. 제품 폴더에서 실행한 프로그램만 받는다. 시험과 빌드 폴더의 실행 파일은 네트워크를 쓰지 않는다.
        static ImageUpscaleRuntime& Instance();
        static ImageUpscaleRuntime& FillModel();
        static QList<ImageUpscaleRuntimeFile> FillModelFiles();
        static QString FillModelDirectory();
        static void EnsureAll(bool FillModel);
        // 불러오는 순서. 앞의 파일을 뒤의 파일이 쓴다.
        static QList<ImageUpscaleRuntimeFile> Files();
        static QString Directory();
        // 어느 스레드에서나 쓴다. 내용이 맞으면 잠금을 돌려주며, 들고 있는 동안에는 아무도 파일을 바꾸지 못한다.
        // 내용이 다르면 파일을 지우고 빈 값을 돌려준다. 다음 Ensure() 가 다시 받는다.
        static std::shared_ptr<void> Verify(const QString& Path, const ImageUpscaleRuntimeFile& File);

        ImageUpscaleRuntime(QString Directory, QList<ImageUpscaleRuntimeFile> Files, bool Network, QObject* Parent = nullptr);
        ~ImageUpscaleRuntime() override;
        State Current() const { return state_; }
        // 다른 프로그램이 받고 있으면 -1
        int Percent() const { return percent_; }
        const QString& Error() const { return error_; }
        // 없으면 받기 시작한다. 실패한 뒤에는 정해 둔 시간이 지나야 다시 받는다.
        void Ensure();
        // 사용자가 '다시 받기'를 눌렀다.
        void Retry();
    signals:
        void Changed();
    private:
        bool installed(const ImageUpscaleRuntimeFile& File) const;
        bool installed() const;
        void begin();
        void next();
        void receive();
        void receiveFile();
        void finish();
        void unpack();
        void stop();
        void fail(const QString& Reason);
        void set(State Value, int Percent = -1, const QString& Error = {});
        void progress();
        const QString directory_;
        const QList<ImageUpscaleRuntimeFile> files_;
        const bool network_;
        State state_ = State::Missing;
        int percent_ = -1, failures_ = 0;
        QString error_;
        QTimer timer_;      // 다른 프로그램을 기다리는 중이거나 실패한 뒤 쉬는 중
        std::unique_ptr<QLockFile> lock_;
        std::unique_ptr<QNetworkAccessManager> manager_;
        QPointer<QNetworkReply> reply_;
        ImageUpscaleRuntimeFile file_;
        QByteArray data_;
        std::unique_ptr<QFile> part_;
        qint64 skip_ = -1;  // -1 = 아직 응답을 보지 않았다
        QFuture<QString> work_;
    };
}
