#include "stdafx.h"
#include "imageUpscaleRuntime.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일
#include "UniqueLibs/ProductDefaults_Edit.hpp"

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"

/// 외부 라이브러리
#include <zlib.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtConcurrentRun>
#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>
#include <qt_windows.h>

namespace hc::document
{
    namespace
    {
        using namespace std::chrono_literals;
        // 버전을 올릴 때는 cmake/ImageUpscale.cmake 와 함께 바꾼다. 시험이 꾸러미와 맞는지 확인한다.
        constexpr char Folder[] = "1.24.4-1.15.4";

        // 압축을 풀어 내용을 확인한 뒤에만 제자리에 둔다. 실패하면 이유를 돌려준다.
        QString Install(const QByteArray& Packed, const ImageUpscaleRuntimeFile& File, const QString& Target)
        {
            QByteArray Bytes(File.size_, Qt::Uninitialized);
            z_stream Stream{};
            // 음수 창 크기: zlib 머리 없는 raw deflate
            if (inflateInit2(&Stream, -MAX_WBITS) != Z_OK) return ImageUpscaleRuntime::tr("압축을 풀지 못했습니다.");
            Stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(Packed.constData()));
            Stream.avail_in = uInt(Packed.size());
            Stream.next_out = reinterpret_cast<Bytef*>(Bytes.data());
            Stream.avail_out = uInt(Bytes.size());
            const int Result = inflate(&Stream, Z_FINISH);
            const bool Complete = Result == Z_STREAM_END && Stream.total_out == uLong(Bytes.size());
            inflateEnd(&Stream);
            if (!Complete || hc::crypto::Sha256::Hash(Bytes).toHex() != File.sha256_)
                return ImageUpscaleRuntime::tr("받은 파일이 제품에 기록된 값과 다릅니다.");
            QSaveFile Out(Target);
            if (!Out.open(QIODevice::WriteOnly) || Out.write(Bytes) != Bytes.size() || !Out.commit())
                return ImageUpscaleRuntime::tr("파일을 저장하지 못했습니다: %1").arg(Out.errorString());
            return {};
        }
    }

    QList<ImageUpscaleRuntimeFile> ImageUpscaleRuntime::Files()
    {
        const QUrl VisualC(QStringLiteral("https://download.visualstudio.microsoft.com/download/pr/45d3b8dd-bced-4b37-9974-142f748d710c/"
            "4aaf54db0bfc9435f7c3660e1a00237a4b556042bfeea64bde44c2e0194e6ee5/Microsoft.VC.14.44.17.14.CRT.Redist.X64.base.vsix"));
        return {
            // onnxruntime.dll 이 쓴다. 제품은 이 런타임을 정적으로 넣어 쓰므로, 재배포 패키지가 없는 컴퓨터에는 없다.
            {QStringLiteral("vcruntime140.dll"), VisualC, 334393, 60515, 124544, "d5e4d9a3e835fa679450145d6a7d94e36573a509317111904d9b3712c30d9066"},
            {QStringLiteral("vcruntime140_1.dll"), VisualC, 1268834, 26435, 49792, "1f2d41c4aa5db0bc33ebf7b66d72943a817d7ce6cbe880502a9403823633093f"},
            {QStringLiteral("msvcp140.dll"), VisualC, 1058682, 183888, 557728, "0f885b509a685d2bbfa652fed26b5fb31d88fbdab0a978c641d1c7b8aa460aa9"},
            {QStringLiteral("msvcp140_1.dll"), VisualC, 2043631, 18153, 35952, "bfad5aef4c63a669e3c140655cdfdf395b6c979b400a447bd5dcb65ed8826c3d"},
            {QStringLiteral("DirectML.dll"),
                QUrl(QStringLiteral("https://api.nuget.org/v3-flatcontainer/microsoft.ai.directml/1.15.4/microsoft.ai.directml.1.15.4.nupkg")),
                142873434, 9332741, 18527776, "9c9e6d822561c6c41b90e6994b3e8857cf1d66dbfb1e0c4c799c7c89b4e92da1"},
            {QStringLiteral("onnxruntime.dll"),
                QUrl(QStringLiteral("https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime.directml/1.24.4/microsoft.ml.onnxruntime.directml.1.24.4.nupkg")),
                6342542, 6039111, 17328152, "e7eedec6a6f26dc39dc948276a75ef6d2bee3fff944d874ceed0bbd3b97bff40"}};
    }
    QString ImageUpscaleRuntime::Directory()
    {
        return QDir(hc::defaults::edit::ImageUpscaleRuntimeDirectory()).filePath(QLatin1String(Folder));
    }
    ImageUpscaleRuntime& ImageUpscaleRuntime::Instance()
    {
        static ImageUpscaleRuntime Runtime(Directory(), Files(), !QStandardPaths::isTestModeEnabled()
            && QFileInfo::exists(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("product-inventory.json"))));
        return Runtime;
    }
    std::shared_ptr<void> ImageUpscaleRuntime::Verify(const QString& Path, const ImageUpscaleRuntimeFile& File)
    {
        const auto Handle = CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(Path).utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (Handle == INVALID_HANDLE_VALUE) return {};
        std::shared_ptr<void> Lock(Handle, CloseHandle);
        hc::crypto::Sha256 Hash;
        std::vector<char> Buffer(size_t(1) << 20);
        DWORD Count = 0;
        // 읽지 못한 것은 내용이 다른 것이 아니다. 지우지 않는다.
        do {
            if (!ReadFile(Handle, Buffer.data(), DWORD(Buffer.size()), &Count, nullptr)) return {};
            Hash.AddData(QByteArrayView(Buffer.data(), qsizetype(Count)));
        } while (Count);
        if (Hash.Result().toHex() == File.sha256_) return Lock;
        Lock.reset();
        QFile::remove(Path);
        return {};
    }

    ImageUpscaleRuntime::ImageUpscaleRuntime(QString Directory, QList<ImageUpscaleRuntimeFile> Files, bool Network, QObject* Parent)
        : QObject(Parent), directory_(std::move(Directory)), files_(std::move(Files)), network_(Network)
    {
        timer_.setSingleShot(true);
        connect(&timer_, &QTimer::timeout, this, [this] { if (installed()) set(State::Ready); else begin(); });
        // 네트워크 객체는 QApplication 보다 오래 살 수 없다.
        if (qApp) connect(qApp, &QCoreApplication::aboutToQuit, this, &ImageUpscaleRuntime::stop);
        if (installed()) state_ = State::Ready;
    }
    ImageUpscaleRuntime::~ImageUpscaleRuntime() { stop(); }
    void ImageUpscaleRuntime::stop()
    {
        timer_.stop();
        // 응답의 신호를 처리하는 중에도 불리므로 바로 지우지 않는다. 응답은 manager_ 와 함께 지워진다.
        if (reply_) { reply_->disconnect(this); reply_->abort(); reply_.clear(); }
        if (manager_) manager_.release()->deleteLater();
        work_.waitForFinished();
        lock_.reset();
        data_ = {};
    }
    bool ImageUpscaleRuntime::installed(const ImageUpscaleRuntimeFile& File) const
    {
        const QFileInfo Info(QDir(directory_).filePath(File.name_));
        return Info.isFile() && Info.size() == File.size_;
    }
    bool ImageUpscaleRuntime::installed() const
    {
        return std::ranges::all_of(files_, [this](const auto& File) { return installed(File); });
    }
    void ImageUpscaleRuntime::set(State Value, int Percent, const QString& Error)
    {
        if (state_ == Value && percent_ == Percent && error_ == Error) return;
        state_ = Value; percent_ = Percent; error_ = Error;
        emit Changed();
    }
    void ImageUpscaleRuntime::Ensure()
    {
        // 받는 중이거나, 다른 프로그램을 기다리거나, 실패한 뒤 쉬고 있다.
        if (lock_ || timer_.isActive()) return;
        if (installed()) { set(State::Ready); return; }
        if (network_) begin(); else set(State::Missing);
    }
    void ImageUpscaleRuntime::Retry()
    {
        if (lock_) return;
        timer_.stop();
        failures_ = 0;
        Ensure();
    }
    void ImageUpscaleRuntime::begin()
    {
        QDir().mkpath(directory_);
        lock_ = std::make_unique<QLockFile>(QDir(directory_).filePath(QStringLiteral("install.lock")));
        lock_->setStaleLockTime(0ms); // 받는 시간에는 한도가 없다. 끝난 프로그램의 잠금은 이 값과 관계없이 풀린다.
        if (!lock_->tryLock()) {
            const bool Busy = lock_->error() == QLockFile::LockFailedError;
            if (!Busy) { fail(tr("파일을 저장하지 못했습니다: %1").arg(QDir::toNativeSeparators(directory_))); return; }
            lock_.reset();
            set(State::Downloading);
            timer_.start(2s);
            return;
        }
        manager_ = std::make_unique<QNetworkAccessManager>();
        next();
    }
    void ImageUpscaleRuntime::next()
    {
        const auto Missing = std::ranges::find_if(files_, [this](const auto& File) { return !installed(File); });
        if (Missing == files_.end()) {
            stop();
            failures_ = 0;
            set(State::Ready);
            return;
        }
        file_ = *Missing;
        data_.clear();
        data_.reserve(file_.packed_);
        skip_ = -1;
        progress();
        QNetworkRequest Request(file_.url_);
        Request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        Request.setRawHeader("User-Agent", "HyperCommander");
        Request.setRawHeader("Accept-Encoding", "identity");
        Request.setRawHeader("Range", "bytes=" + QByteArray::number(file_.offset_) + '-' + QByteArray::number(file_.offset_ + file_.packed_ - 1));
        Request.setTransferTimeout(30s);
        reply_ = manager_->get(Request);
        connect(reply_, &QNetworkReply::readyRead, this, &ImageUpscaleRuntime::receive);
        connect(reply_, &QNetworkReply::finished, this, &ImageUpscaleRuntime::finish);
    }
    void ImageUpscaleRuntime::receive()
    {
        auto Bytes = reply_->readAll();
        if (skip_ < 0) {
            const int Status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            // 부분 요청을 모르는 중간 서버는 꾸러미를 처음부터 보낸다. 앞부분은 버린다.
            if (Status == 200) skip_ = file_.offset_;
            else if (Status == 206 && reply_->rawHeader("Content-Range").startsWith("bytes " + QByteArray::number(file_.offset_) + '-')) skip_ = 0;
            else return; // 오류 본문. finish() 가 처리한다.
        }
        const auto Skipped = std::min<qint64>(skip_, Bytes.size());
        skip_ -= Skipped;
        data_.append(QByteArrayView(Bytes).sliced(Skipped).first(std::min<qint64>(Bytes.size() - Skipped, file_.packed_ - data_.size())));
        progress();
        if (data_.size() == file_.packed_) unpack();
    }
    void ImageUpscaleRuntime::finish()
    {
        const int Status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        fail(Status >= 400 ? tr("서버가 거절했습니다(HTTP %1).").arg(Status)
            : reply_->error() != QNetworkReply::NoError ? reply_->errorString() : tr("서버가 보낸 내용이 모자랍니다."));
    }
    void ImageUpscaleRuntime::unpack()
    {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_.clear();
        auto* Watcher = new QFutureWatcher<QString>(this);
        connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher] {
            Watcher->deleteLater();
            if (!lock_) return; // 그 사이에 멈췄다
            if (const auto Error = Watcher->result(); !Error.isEmpty()) fail(Error); else next();
        });
        work_ = QtConcurrent::run([Data = std::exchange(data_, {}), File = file_, Target = QDir(directory_).filePath(file_.name_)] { return Install(Data, File, Target); });
        Watcher->setFuture(work_);
    }
    void ImageUpscaleRuntime::fail(const QString& Reason)
    {
        qWarning("waifu2x runtime: %s", qUtf8Printable(Reason));
        stop();
        // 켜자마자 네트워크가 없을 수 있다. HyperCommander 는 며칠씩 켜 두므로 다시 시도한다.
        constexpr std::chrono::minutes Waits[] = {1min, 10min, 60min};
        timer_.start(Waits[std::min<size_t>(size_t(failures_++), std::size(Waits) - 1)]);
        set(State::Failed, -1, Reason);
    }
    void ImageUpscaleRuntime::progress()
    {
        qint64 Done = data_.size(), Total = 0;
        for (const auto& File : files_) { Total += File.packed_; if (installed(File)) Done += File.packed_; }
        set(State::Downloading, int(Done * 100 / std::max<qint64>(1, Total)));
    }
}
