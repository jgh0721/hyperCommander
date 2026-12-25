#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QRect>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QVector>

#include <fpdfview.h>

#include <functional>
#include <memory>

class QObject;
class QTemporaryFile;

/// PDFium 은 문서가 달라도 글꼴 · 글리프 · 이미지 상태를 프로세스 전체가 나눠 쓰고 스레드에 안전하지 않다.
/// 그래서 어느 문서든, 어느 스레드에서든 모든 PDFium 호출은 이 문을 쥐고 한다.
/// 화면 스레드가 기다리면 작업 스레드는 그리던 조각을 멈추고 먼저 내준다. 같은 스레드에서 겹쳐 쥘 수 있다.
class PdfiumLock final
{
public:
    enum Mode { Wait, Try };
    explicit PdfiumLock(Mode Mode = Wait);
    ~PdfiumLock();
    PdfiumLock(const PdfiumLock&) = delete;
    PdfiumLock& operator=(const PdfiumLock&) = delete;
    explicit operator bool() const { return held_; }

private:
    bool held_ = false;
};

/// 열린 문서 하나의 그리기 · 찾기 작업. 프로세스에 하나뿐인 작업 스레드가 모든 문서의 일을 급한 순서로 처리한다.
///
/// 그리기용 문서는 편집하는 문서와 따로 한 번만 열어 두고, 최근 쪽도 열어 둔 채 다시 쓴다. 편집은 SetSource 로
/// 새 바이트를 넘길 때만 반영되므로 그리다 멈춘 쪽이 편집이나 닫기로 무효가 되는 일이 없다.
class PDFRenderSession final
{
public:
    enum class Rank { Visible, Ahead, Thumbnail };

    /// 쪽 전체를 pixels_ 크기로 그릴 때의 조각들. 조각은 회전 전 쪽의 물리 픽셀 좌표이고, 그림은 회전해서 돌려준다.
    struct Request
    {
        int             page_ = -1;
        QSize           pixels_;
        int             rotation_ = 0;
        int             revision_ = 0;
        Rank            rank_ = Rank::Visible;
        QList<QRect>    tiles_;

        bool SamePicture(const Request& Other) const
        {
            return page_ == Other.page_ && pixels_ == Other.pixels_ && rotation_ == Other.rotation_
                && revision_ == Other.revision_ && (rank_ == Rank::Thumbnail) == (Other.rank_ == Rank::Thumbnail);
        }
    };

    /// images_ 는 request_.tiles_ 와 같은 순서다. 그리지 못한 쪽이면 비어 있다.
    struct Rendered
    {
        Request         request_;
        QList<QImage>   images_;
    };

    struct Match
    {
        int             page_ = -1;
        int             start_ = -1;
        int             count_ = 0;
        QList<QRectF>   rects_;     // left, bottom, width, height (PDF 좌표)
    };

    /// 찾기는 시작 쪽부터 앞으로 가다가 처음으로 돌아온다. matches_ 는 그 순서이고 한 쪽의 결과는 한 번에 온다.
    struct Found
    {
        QList<Match>    matches_;
        int             pages_ = 0;     // 이번까지 훑은 쪽 수
        bool            done_ = false;
    };

    /// Notify 는 결과가 생기면 Receiver 의 스레드에서 불린다. 여러 결과가 한 번으로 합쳐질 수 있다.
    PDFRenderSession(QObject* Receiver, std::function<void()> Notify, const QString& TracePath);
    /// 기다리지 않는다. 하던 일은 다음 멈출 수 있는 곳에서 그치고 문서는 작업 스레드가 닫는다.
    ~PDFRenderSession();
    PDFRenderSession(const PDFRenderSession&) = delete;
    PDFRenderSession& operator=(const PDFRenderSession&) = delete;

    void SetSource(const QByteArray& Bytes, std::shared_ptr<QTemporaryFile> Backing);
    /// 할 일 전체를 급한 순서로 바꿔 넣는다. 목록에 없는 일은 버려지고, 그리던 조각이 아직 필요하면 이어 간다.
    void SetRenders(QList<Request> Requests);
    void StartSearch(const QString& Text, int FirstPage, int PageCount);
    void CancelSearch();
    void RequestPageSizes(int PageCount);
    /// 열어 둔 쪽과 그 안의 풀린 이미지를 놓는다. 다음 요청 때 다시 연다.
    void ReleasePages();

    QList<Rendered> TakeRendered();
    Found           TakeFound();
    /// 0쪽부터 모든 쪽의 크기. 다 재기 전에는 비어 있다.
    QList<QSizeF>   TakePageSizes();

    /// 작업 스레드가 살아 있는가. 마지막 문서가 닫히면 끝난다.
    static bool WorkerActive();

    /// PDFium 은 비트맵 끝에 걸린 글자를 온전한 글자와 다르게 다듬는다. 이만큼 넓게 그린 뒤 잘라 내면 이음매가 남지 않는다.
    static constexpr int Bleed = 64;

    struct State;

private:
    std::shared_ptr<State> state_;
};
