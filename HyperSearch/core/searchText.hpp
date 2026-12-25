#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QString>

namespace hc::search::text
{
    // Main.dc.html의 조건 줄, 자동 완성, 상태 띠. 색과 단축키 처리는 화면이 맡는다.
    inline const QString Invalid = "구문 오류";
    inline const QString Unknown = "‘%1:’ 는 쓸 수 없는 조건이라 찾지 않았습니다 — %2";
    inline const QString DateHint = "색인에는 수정한 날짜만 있어 dm: 을 씁니다";
    inline const QString TagHint = "미디어 태그는 artist: · year: · tag.photo.camera: 처럼 씁니다";
    inline const QString KeyHint = "쓸 수 있는 조건은 ext: size: dm: path: parent: attrib: file: folder: · 미디어 태그 artist: year: …";
    inline const QString TagUnsupported = "색인기가 미디어 태그 검색을 지원하지 않습니다";
    inline const QString TagContent = "내용 검색에는 미디어 태그 조건을 함께 쓸 수 없습니다";
    inline const QString TagStep = "미디어 태그 조건은 검색어에만 쓸 수 있습니다";
    inline const QString TagOr = "미디어 태그 조건에는 | 를 쓸 수 없습니다 — 그리고만 됩니다";
    inline const QString ContentPosition = "content: 는 검색어 맨 앞에서만 씁니다 — 내용 검색은 문구 하나로 찾습니다 (Alt+2)";
    inline const QString SizeUnit = "size: 단위 ‘%1’ 를 알 수 없습니다 — b · kb · mb · gb · tb 를 씁니다";
    inline const QString SizeNumber = "size: 값은 >10mb · 1mb..16mb 처럼 숫자로 씁니다";
    inline const QString BadDate = "dm: ‘%1’ 는 날짜로 읽을 수 없습니다 — today · thisweek · last7days · 2026-12 처럼 씁니다";
    inline const QString BadAttributes = "attrib: 에는 h s r d a 만 씁니다";
    inline const QString BadRegex = "정규식이 올바르지 않습니다 — %1";
    inline const QString Dim = "· 이전 결과를 흐리게 둡니다";
    inline const QString BadName = "빈 이름, 여러 줄 이름 또는 이미 있는 이름은 사용할 수 없습니다.";
    inline const QString BadKey = "알 수 없는 조건 — 쿼리 전체가 무효가 됩니다";
    inline const QString BadTag = "tag: 는 없습니다 — artist: · year: · tag.photo.camera: 처럼";
    inline const QString BadDateKey = "만든 · 연 날짜는 색인에 없습니다 — dm: (수정한 날짜)";
    inline const QString Extensions = "확장자 — 지금 검색어에 더했을 때 일치 수";
    inline const QString ExtensionHint = "; 로 이어 쓰면 여러 개";
    inline const QString Sizes = "크기 — 비교 > < >= <= · 범위 a..b · 단위 b kb mb gb tb";
    inline const QString Dates = "수정한 날짜 — 범위 a..b 도 씁니다";
    inline const QString Attributes = "속성 — 글자를 이어 쓰면 모두 가진 항목";
    inline const QString Folders = "폴더 — 바로 아래 항목만 (하위 폴더 제외)";
    inline const QString Paths = "경로 — 포함";
    inline const QString Media = "미디어 태그";
    inline const QString MediaValues = "미디어 태그 — 미디어 파일만 · 그리고만";
    inline const QString Camera = "카메라", Codec = "동영상 코덱";
    inline const QString SizeAbove = "%1 넘는 파일", SizeBelow = "%1 안 되는 파일";
    inline const QString SizeRange = "1 – 16 MB", YearMonth = "yyyy년 M월";
    inline const QString Yesterday = "어제", LastWeek = "지난주", LastSeven = "최근 7일";
    inline const QString ArchiveBit = "보관";
    inline const QString PathHint = "경로에 포함", ParentHint = "바로 위 폴더", NameHint = "이름에서만";
    inline const QString FileHint = "파일만", FolderHint = "폴더만", AttributeHint = "속성 h s r d a";
    inline const QString WordHint = "단어 단위", ExactHint = "이름 전체 일치", StartsHint = "이름 시작", EndsHint = "이름 끝";
    inline const QString ContentHint = "파일 내용 (맨 앞에서만)", TagIds = "미디어 태그 · 카메라 · 코덱 …";
    inline const QString ArtistExample = "artist:현장", ParentExample = "parent:D:\\Downloads", PathExample = "path:보관";
    inline const QString Condition = "조건", Value = "값", Folder = "폴더", Error = "오류", File = "파일";
    inline const QString Recent = "최근 검색", Saved = "저장한 검색", HistoryBadge = "최근", SavedBadge = "저장";
    inline const QString Jump = "바로 가기", InitialJump = "바로 가기 — 초성 일치";
    inline const QString Content = "내용", Mode = "모드", Phrase = "이 검색어 전체를 문구 하나로 내용에서 찾습니다";
    inline const QString NoSnippet = "발췌 없음", Hits = "%1곳", Count = "%1개";
    inline const QString All = "전체 · %1", AllItems = "모든 항목", ReceiveAll = "끝까지 받기";

    inline const QString Building = "%1 색인을 다시 만드는 중입니다.";
    inline const QString BuildingBody = "지금은 이전 색인으로 찾습니다 — 그 뒤에 생긴 %1 항목은 끝난 다음에 나타납니다.";
    inline const QString Offline = "%1 (%2)가 연결되어 있지 않아 %1 는 찾지 않았습니다.";
    inline const QString OfflineBody = "디스크를 연결하면 색인기가 따라잡은 뒤 다시 찾습니다.";
    inline const QString Changed = "찾는 사이에 색인이 바뀌어 남은 결과를 받지 못했습니다.";
    inline const QString ChangedBody = "받은 결과만 보여 줍니다 — 색인 결과는 자동으로 갱신되지 않습니다.";
    inline const QString ContentTitle = "내용 검색 — 문구 하나로 찾습니다.";
    inline const QString ContentBody = "확장자 · 날짜 · 크기 조건은 받은 결과에서 거르고, ‘일치한 내용’ 은 보이는 행만 색인기에 발췌를 요청해 채웁니다 · 내용 색인 문서 %1개.";
    inline const QString Progress = "진행 보기", Retry = "다시 찾기 F5", ContentSettings = "내용 색인 설정";
    inline const QString Service = "색인 서비스에 연결할 수 없습니다";
    inline const QString Reconnect = "자동으로 다시 연결하는 중 · 3번 중 %1번째 (%2초 뒤)";
    inline const QString What = "검색어를 색인기(hc-indexd)에 보내지 못했습니다.";
    inline const QString Why = "색인기가 실행 중이 아닙니다. 실행 방식이 ‘기본’ 이면 마지막 HC 창을 닫을 때 함께 멈춥니다.";
    inline const QString Impact = "지금은 결과를 보여 줄 수 없습니다. 검색어와 조건은 그대로 둡니다.";
    inline const QString Start = "색인기 시작", Settings = "색인 설정 열기", Fallback = "Everything 으로 찾기";
    inline const QString Empty = "‘%1’ 와 일치하는 항목이 없습니다";
    inline const QString EmptyFiltered = "조건 %1개가 함께 걸려 있습니다. 경로까지 찾거나 조건을 지우거나, 파일 내용에서 찾아 보세요.";
    inline const QString LostRows = "%1의 결과는 끊기기 전에 받은 것";
    inline const QString EmptyName = "이름에서만 찾았습니다. 경로까지 찾거나 파일 내용에서 찾아 보세요.";
}
