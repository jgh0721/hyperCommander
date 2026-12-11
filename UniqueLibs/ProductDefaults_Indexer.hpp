#pragma once
#include <QJsonObject>
#include <QJsonArray>
#include <QDir>

namespace hc::index
{
    inline constexpr int DefaultIdleTimeoutMs = 30000;
    // 본문 색인 메모리 델타의 포스팅 상한(content.updatePostings·buildPostings) 허용 범위.
    // 10만 미만이면 델타 레코드가 너무 잘게 쪼개지고, 3,200만이면 엔진 델타가 GB 단위가 되므로 그 사이만 받는다.
    inline constexpr qint64 MinContentPostings = 100000, MaxContentPostings = 32000000;
    inline constexpr bool ContentPostingLimitValid(qint64 Value) { return Value >= MinContentPostings && Value <= MaxContentPostings; }
    inline const QString DefaultCompatibilityInstance = QStringLiteral("1.5a");
    inline QStringList ContentExcludedFolders(const QStringList& Additional)
    {
        QStringList Folders{"System Volume Information", "$RECYCLE.BIN", "Temp", "TMP", "SystemTemp", "Temporary Internet Files"};
        const QDir Temporary(QDir::tempPath());
        if (!Temporary.isRoot() && !Folders.contains(Temporary.dirName(), Qt::CaseInsensitive))
            Folders.append(Temporary.absolutePath());
        for (const auto& Entry : Additional) {
            const auto Path = QDir::fromNativeSeparators(Entry.trimmed());
            if (Path.isEmpty()) continue;
            const auto Clean = QDir::cleanPath(Path);
            if (!Folders.contains(Clean, Qt::CaseInsensitive)) Folders.append(Clean);
        }
        return Folders;
    }
    inline QJsonObject DefaultIndexerConfig()
    {
        return {{"schema", 1}, {"volumes", QJsonObject{{"auto", true}, {"removable", true}, {"include", QJsonArray{}}, {"exclude", QJsonArray{}}}},
            {"exclude", QJsonArray{"System Volume Information", "$RECYCLE.BIN"}}, {"hiddenAndSystem", true},
            // notifyWake: 대기형 변경 기록 읽기를 못 하는 볼륨(일반 권한, ReFS)에서 루트 변경 알림으로 바로 읽는다.
            // 끄면 refsActiveMs/refsIdleMs 주기 읽기만 한다(알림은 그 주기 읽기의 안전망 위에 얹은 깨우기 신호다).
            {"tracking", QJsonObject{{"ntfsWait", true}, {"refsActiveMs", 250}, {"refsIdleMs", 2000}, {"notifyWake", true}}},
            {"merge", QJsonObject{{"deltaEntries", 100000}, {"displacedPercent", 20}}}, {"initialPriority", "low"}, {"threads", 0},
            // 본문 색인 v2: tokenizer hcko2, 메모리 델타 포스팅 상한(갱신·구축), HTML 태그 제거(기본 끔), 색인 파일 위치(빈 값 = 데이터 폴더).
            {"content", QJsonObject{{"enabled", false}, {"roots", QJsonArray{}}, {"exclude", QJsonArray{".git", "_build", "node_modules"}},
                {"maxFileKb", 512}, {"text", true}, {"office", false}, {"tokenizer", "hcko2"},
                {"updatePostings", 2000000}, {"buildPostings", 4000000}, {"stripHtml", false}, {"location", ""}}},
            {"compatibility", QJsonObject{{"sdk2", false}, {"sdk3", false}, {"instance", DefaultCompatibilityInstance}}}, {"log", QJsonObject{{"level", "normal"}}}};
    }
}
