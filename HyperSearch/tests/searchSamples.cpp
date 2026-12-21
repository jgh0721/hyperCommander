#include "stdafx.h"
#include "core/completionModel.hpp"

using namespace hc::search;

CompletionInput Example(const QString& Source)
{
    CompletionInput In;
    In.source_ = Source;
    In.hideInaccessible_ = false;
    In.facets_ = DefaultFacets({{"C:", "로컬 디스크"}, {"D:", "작업"}, {"E:", "보관"}});
    const QStringList Recent{"2026 사업계획", "ext:pdf dm:thismonth", "parent:D:\\Downloads size:>10mb", "ㅎㅇㄹ ext:docx"};
    for (auto It = Recent.crbegin(); It != Recent.crend(); ++It) In.history_.Record(*It, SearchHistory::Event::Enter);
    In.history_.Save({"이번 주 문서", "ext:pdf;docx;xlsx;pptx dm:thisweek"});
    In.history_.Save({"큰 동영상", "ext:mp4;mkv size:>100mb"});
    In.history_.Save({"HC 소스", "path:D:\\Projects\\HyperCommander\\src ext:cpp;hpp"});
    In.fields_ = {"tag.title", "tag.artist", "tag.album", "tag.year", "tag.rating", "tag.photo.camera", "tag.video.codec"};
    In.tagValues_["tag.artist"] = {"현장 팀", "공유 음악단"};
    In.tagValues_["tag.photo.camera"] = {"Sony A7 IV", "Galaxy S26", "Galaxy S26", "Sony A7 IV"};
    In.tagValues_["tag.year"] = {"2025", "2026"};
    In.tagValues_["tag.rating"] = {"4", "5", "3"};

    // Main.dc.html files()의 순서와 기준일에서의 거리 유지. 경로는 색인기의 / 표기.
    const auto Add = [&](QString Path, qint64 Size, const QString& Date, quint32 Attributes = FILE_ATTRIBUTE_ARCHIVE) {
        auto Time = QDateTime::fromString(Date, "yyyy-MM-dd HH:mm");
        Time = Time.addSecs(41).addDays(QDate(2026, 12, 20).daysTo(QDate::currentDate()));
        In.rows_.append({Path, quint64(std::max<qint64>(0, Size)),
            quint64(Time.toMSecsSinceEpoch() + 11644473600000LL) * 10000, Size < 0 ? FILE_ATTRIBUTE_DIRECTORY : Attributes});
    };
    Add("D:/Projects/HyperCommander/설계 문서/2026 사업계획서.pdf", 52449, "2026-12-15 16:20");
    Add("D:/Projects/HyperCommander/설계 문서/2026 사업계획서 (수정).pdf", 53880, "2026-12-17 09:02");
    Add("D:/업무/보고/2026 상반기 보고서.pdf", 2527068, "2026-07-03 18:11");
    Add("D:/업무/보고/2026 하반기 보고서.pdf", 2611002, "2026-12-19 17:45");
    Add("D:/업무/실적/2026 1분기 실적.xlsx", 46817, "2026-04-08 10:05");
    Add("D:/업무/2026 연간 일정.xlsx", 31220, "2026-01-05 09:30");
    Add("D:/업무/행사/2026 송년회.pptx", 8808448, "2026-12-16 14:12");
    Add("D:/Projects/HyperCommander/설계 문서/회의록 2026-12-18.docx", 28672, "2026-12-18 11:20");
    Add("D:/Projects/HyperCommander/설계 문서/회의록 2026-12-11.docx", 27310, "2026-12-11 11:05");
    Add("C:/Users/공유/동영상/회의 녹화 2026-12-18.mp4", 1331439616, "2026-12-18 12:01");
    Add("C:/Users/공유/사진/2026 겨울", -1, "2026-12-12 08:16");
    Add("C:/Users/공유/사진/2026 겨울/IMG_20261212_0815.jpg", 1604321, "2026-12-12 08:15");
    Add("C:/Users/공유/사진/2026 겨울/IMG_20261212_0816.jpg", 1153402, "2026-12-12 08:16");
    Add("C:/Users/공유/사진/2026 겨울/IMG_20261210_2102.jpg", 826737, "2026-12-10 21:02");
    Add("C:/Users/공유/사진/스크린샷/스크린샷 2026-12-19 213955.png", 214311, "2026-12-19 21:39");
    Add("E:/보관/2026/2026 워크숍 사진.zip", 224395264, "2026-09-30 19:40");
    Add("D:/Downloads/견적서_2026-11.pdf", 524288, "2026-11-02 15:44");
    Add("D:/Downloads/세금계산서 2026-10.pdf", 187904, "2026-10-31 09:12", FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY);
    Add("D:/Downloads/2026-12 카드 명세서.xlsx", 20480, "2026-12-14 12:09");
    Add("E:/백업/backup-2026-12-01.7z", 4080218931, "2026-12-01 03:00");
    Add("D:/Projects/HyperCommander/logs/로그 2026-12.gz", 3460300, "2026-12-19 23:59");
    Add("D:/Downloads/HyperCommander-2026.12.10.1.zip", 96468992, "2026-12-10 13:31");
    Add("D:/Projects/HyperCommander/_build/package/hc-2026.12.20.1-portable.zip", 97517568, "2026-12-20 11:58");
    Add("E:/보관/2026/2026 사업계획 발표.mp4", 612368384, "2026-01-21 16:00");
    Add("E:/보관/2025/2025 사업계획서.pdf", 50073, "2025-01-14 10:22");
    Add("E:/보관/2025/2025 결산 보고서.pdf", 3355443, "2025-02-20 17:03");
    Add("E:/보관/2024/2024 사업계획서.pdf", 45056, "2024-01-10 09:41");
    Add("E:/보관/2025/사업계획 발표.pptx", 8808448, "2025-01-20 13:00");
    Add("D:/Projects/HyperCommander/src/main.cpp", 649, "2026-12-18 08:47");
    Add("D:/Projects/HyperCommander/src/search/searchWindow.cpp", 39117, "2026-12-20 10:31");
    Add("D:/Projects/HyperCommander/src/search/searchWindow.hpp", 4198, "2026-12-20 10:31");
    Add("D:/Projects/HyperIndexer/src/queryParser.cpp", 23450, "2026-12-19 21:40");
    Add("D:/Projects/HyperCommander/config.json", 269, "2026-12-17 09:31");
    Add("D:/Projects/HyperCommander/README.rst", 469, "2026-12-09 13:15", FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_READONLY);
    Add("C:/Users/공유/문서/메모.txt", 390, "2026-12-18 07:58");
    Add("C:/Users/공유/음악/배경 음악.mp3", 4404019, "2026-11-30 19:25");
    Add("C:/Users/공유/음악/현장 녹음.flac", 29464985, "2026-12-05 09:40");
    Add("C:/Users/공유/사진/겨울 호수.jpg", 1604321, "2025-12-12 08:15");
    Add("C:/Users/공유/사진/desktop.ini", 282, "2025-03-02 10:00", FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    Add("D:/Projects/HyperCommander/작업 목록.db", 20480, "2026-12-14 12:09");
    Add("C:/Program Files/HyperCommander/HyperCommander.exe", 19084288, "2026-12-20 11:56");
    Add("C:/Program Files/HyperCommander/HyperIndexer/hc-indexd.exe", 6396928, "2026-12-20 11:56");
    Add("D:/Projects/HyperCommander/설계 문서", -1, "2026-12-20 09:12");
    return In;
}
