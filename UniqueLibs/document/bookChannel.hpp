#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLatin1StringView>

// 문서 탭과 뷰어가 같은 키를 쓰되 양쪽 모두 책장 저장소에 의존하지 않는다.
namespace hc::document::book
{
    inline constexpr int ProtocolVersion = 1;

    inline constexpr QLatin1StringView Book{ "book" };
    inline constexpr QLatin1StringView Version{ "version" };
    inline constexpr QLatin1StringView VolumeId{ "volumeId" };
    inline constexpr QLatin1StringView Binding{ "binding" };
    inline constexpr QLatin1StringView Kind{ "kind" };
    inline constexpr QLatin1StringView Episodic{ "episodic" };
    inline constexpr QLatin1StringView Position{ "position" };
    inline constexpr QLatin1StringView Page{ "page" };
    inline constexpr QLatin1StringView PageCount{ "pageCount" };
    inline constexpr QLatin1StringView PageId{ "pageId" };
    inline constexpr QLatin1StringView PageName{ "pageName" };
    inline constexpr QLatin1StringView Part{ "part" };
    inline constexpr QLatin1StringView Relative{ "relative" };
    inline constexpr QLatin1StringView Progress{ "progress" };
    inline constexpr QLatin1StringView Locator{ "locator" };
    inline constexpr QLatin1StringView Rtl{ "rtl" };
    inline constexpr QLatin1StringView Previous{ "previous" };
    inline constexpr QLatin1StringView Next{ "next" };
    inline constexpr QLatin1StringView Title{ "title" };
    inline constexpr QLatin1StringView Cover{ "cover" };
    inline constexpr QLatin1StringView Rating{ "rating" };
    inline constexpr QLatin1StringView AskNext{ "askNext" };
    inline constexpr QLatin1StringView FinishOnLastPage{ "finishOnLastPage" };
    inline constexpr QLatin1StringView Seq{ "seq" };
    inline constexpr QLatin1StringView Event{ "event" };
    inline constexpr QLatin1StringView Ack{ "ack" };
    inline constexpr QLatin1StringView Direction{ "direction" };
    inline constexpr QLatin1StringView Error{ "error" };
    inline constexpr QLatin1StringView LastPage{ "lastPage" };
    inline constexpr QLatin1StringView ReadablePages{ "readablePages" };
    inline constexpr QLatin1StringView Ready{ "ready" };
    inline constexpr QLatin1StringView Finished{ "finished" };
    inline constexpr QLatin1StringView Preview{ "preview" };
    inline constexpr QLatin1StringView PrivateReading{ "privateReading" };

    inline constexpr QLatin1StringView HostShortcuts{ "hostShortcuts" };
    inline constexpr QLatin1StringView HostAction{ "book.command" };
    inline constexpr QLatin1StringView CommandId{ "commandId" };
    inline constexpr QLatin1StringView ConfigureAction{ "book.configure" };
    inline constexpr QLatin1StringView AckAction{ "book.ack" };
    inline constexpr QLatin1StringView DirectionAction{ "book.direction" };
    inline constexpr QLatin1StringView StepAction{ "book.step" };
    inline constexpr QLatin1StringView RateAction{ "book.rate" };
    inline constexpr QLatin1StringView ShelfAction{ "book.shelf" };
    inline constexpr QLatin1StringView EndAction{ "book.end" };
    inline constexpr QLatin1StringView RetryAction{ "book.retry" };
    inline constexpr QLatin1StringView LocateAction{ "book.locate" };
    inline constexpr QLatin1StringView RemoveAction{ "book.remove" };
    inline constexpr QLatin1StringView FolderAction{ "book.folder" };
    inline constexpr QLatin1StringView UnlockAction{ "book.unlock" };
}
