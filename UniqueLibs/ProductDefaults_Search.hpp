#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonObject>

namespace hc::defaults::search
{
    inline constexpr auto ConfigFileName = "HyperSearch.json";
    inline constexpr int Schema = 1, HistoryLimit = 20, CandidateLimit = 8;

    // 여러 PC의 결과에만 쓰는 열 너비. 이름 · 경로 · 크기 · 수정한 날짜 · 속성 · PC 순서이며 두 줄 보기에는 경로가 없다.
    // Settings()에 넣으면 이 값이 없는 예전 설정 파일을 손상본으로 읽으므로 따로 둔다.
    inline QJsonObject PeerWidths()
    {
        return {{"peerWidths", QJsonArray{520,470,210,430,150,220}}, {"peerScreenWidths", QJsonArray{540,500,210,380,150,220}},
            {"peerTwoLineWidths", QJsonArray{470,120,210,80,120}}};
    }

    inline QJsonObject Settings()
    {
        const auto Font = [](QString Mode, QString Family, int Pixels) {
            return QJsonObject{{"mode", Mode}, {"family", Family}, {"pixels", Pixels}};
        };
        return {
            {"general", QJsonObject{{"open", "last"}, {"resident", true}, {"logon", true}, {"globalEnabled", true},
                {"hcScope", "current"}, {"location", "hc"}, {"send", "activeNewTab"}}},
            {"search", QJsonObject{{"scope", ""}, {"options", 0}, {"delayMs", 180}, {"initials", true},
                {"partialLast", true}, {"pageSize", 1000}, {"sort", "name"}, {"descending", false},
                {"hideInaccessible", true}, {"everythingFallback", false}, {"content", false}}},
            {"complete", QJsonObject{{"enabled", true}, {"limit", CandidateLimit}, {"counts", true},
                {"shortcuts", true}, {"historyLimit", HistoryLimit}, {"confirmedOnly", true}}},
            {"list", QJsonObject{{"density", "normal"}, {"lines", 2}, {"highlight", true},
                {"visible", QJsonArray{true, true, true, true, true}}, {"widths", QJsonArray{30,25,13,23,9}},
                {"screenWidths", QJsonArray{31,28,13,20,8}}, {"twoLineWidths", QJsonArray{54,14,23,9}}}},
            {"font", QJsonObject{{"screen", Font("custom", "Malgun Gothic", 15)},
                {"mono", Font("custom", "Cascadia Mono", 12)}, {"list", Font("hc", "D2Coding ligature", 21)},
                {"header", Font("list", "D2Coding ligature", 21)}, {"preview", Font("mono", "Cascadia Mono", 12)},
                {"roles", QJsonObject{{"body",15}, {"query",16}, {"title",20}, {"description",12}}}}},
            {"dock", QJsonObject{{"filter", "auto"}, {"preview", "right"}, {"restore", true},
                {"follow", true}, {"maxMB", 64}, {"viewerRules", "hc"}}},
            {"look", QJsonObject{{"theme", "hc"}, {"accent", "hc"}}},
            {"keys", QJsonObject{{"global", "Ctrl+Alt+Space"}, {"refine", "Ctrl+S"}, {"complete", "Ctrl+Space"},
                {"recent", "Alt+Down"}, {"case", "Alt+C"}, {"word", "Alt+W"}, {"path", "Alt+P"},
                {"regex", "Alt+R"}, {"name", "Alt+1"}, {"content", "Alt+2"}, {"preview", "Ctrl+Q"},
                {"follow", "Ctrl+Alt+F11"}, {"location", "Ctrl+Enter"}, {"refresh", "F5"}, {"save", "Ctrl+D"}}},
            // 실시간 상태, 버전, 파일 경로는 실행할 때 얻는다. 스냅샷은 설정에 남기지 않는다.
            {"about", QJsonObject{{"status", "indexer"}, {"volumes", "indexer"}, {"content", "indexer"},
                {"version", "product"}, {"config", ConfigFileName}}},
            {"layout", QJsonObject{{"geometry", ""}, {"state", ""}, {"lastQuery", ""}, {"lastScope", ""},
                {"lastOptions", 0}, {"lastContent", false}}}
        };
    }
}
