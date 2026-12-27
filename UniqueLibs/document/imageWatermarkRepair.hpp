#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QImage>
#include <QList>
#include <QSet>
#include <QStringList>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include "imageFill.hpp"
#include "imageWatermark.hpp"
#include "imageWatermarkMarks.hpp"

namespace hc::document::watermark
{
    // 한 장을 고치는 데 필요한 모든 값. 화면 표시와 변환해서 저장이 같은 계산을 쓴다.
    struct RepairTask
    {
        QImage image_;
        QSize original_;
        bool fixed_ = false;      // 사용자가 이 장에 직접 정한 rule_ 을 그대로 쓴다.
        bool first_ = false;      // 화의 첫 장은 기존 방식이 저절로 고치지 않는다.
        bool scan_ = false;       // 정한 패턴이 없어도 찾는다.
        bool suggest_ = true;     // 사용자가 확인할 후보도 찾는다. 저장할 때는 쓸 곳이 없다.
        bool filling_ = false;    // 되살리지 못한 곳을 뒤이어 AI 로 채운다.
        bool studied_ = false;    // 책이나 화의 표식을 모두 배웠다. 가까운 몇 장에서 어림한 로고로는 고치지 않는다.
        int policy_ = 0, strength_ = 90;
        Pattern rule_, scoped_, previous_; // 이 장 · 이번 화에 정한 패턴과, 이 화에서 앞서 찾은 로고
        QList<Pattern> profiles_;
        QList<QImage> samples_;   // 이 장과 가까운 장들
        SourceSizes sizes_;
        QList<Mark> known_;
        QSet<QString> enabled_;   // known_ 가운데 고칠 표식
        QSet<QString> refused_;   // 사용자가 끈 표식. 배우지 않은 내장 로고도 이 이름으로 끈다.
        // 사용자가 켜고 끈 것을 따르고, 고른 적이 없으면 인쇄된 표식만 남긴다.
        void Use(const QList<Mark>& Marks, const QHash<QString, bool>& Choices);
    };
    struct RepairOutcome
    {
        Pattern rule_;
        QString reason_;
        QImage display_;          // 바뀐 것이 없으면 비어 있다.
        QList<ImageFillHole> holes_;
        QList<MarkRepair::Item> items_;
        QStringList recognized_, review_, overlap_;
        bool automatic_ = false, verified_ = false, replaced_ = false;
    };
    // 손상됐거나 이보다 큰 장은 고치지 않는다.
    bool Repairable(const QImage& Image);
    RepairOutcome RepairPage(const RepairTask& Task, std::stop_token Stop);
}

namespace hc::document
{
    struct ImageBook;
    // 변환해서 저장이 쓰는 워터마크 보정. 창을 열 때의 규칙을 담아 두므로 읽던 책이나 설정이 바뀌어도 미리 본 대로 저장한다.
    // 아직 화면에 나온 적이 없는 쪽도 원본 크기로 읽어 화면과 같은 계산으로 고친다. 여러 작업 스레드가 함께 쓴다.
    class ImageWatermarkCleaner final
    {
    public:
        struct Rules
        {
            int policy_ = 3, strength_ = 90;
            QList<watermark::Pattern> profiles_;
            QHash<int, watermark::Pattern> pages_, chapters_; // 사용자가 쪽과 화에 정한 패턴
            QSet<int> excluded_;
            QList<watermark::Mark> marks_;
            QHash<QString, bool> choices_;
            bool whole_ = false;  // 책 전체를 읽을 수 있어 표식을 끝까지 배운다.
            bool learn_ = false;  // 이 책의 표식을 아직 다 배우지 않았다.
            bool survey_ = false; // 몇 장에만 찍힌 표식을 찾으려고 책 전체를 훑은 적이 없다.
            QHash<int, QStringList> lessons_; // 화마다 배우는 책에서 이미 배운 화의 첫 쪽과 그 표식
        };
        struct Page { QImage image_; QString error_, warning_; bool animated_ = false; };
        ImageWatermarkCleaner(std::shared_ptr<ImageBook> Book, Rules Values);
        // 책 전체에서 고루 뽑은 장으로 되풀이되는 표식을 배운다. 끝까지 마치면 다시 하지 않는다.
        void Learn(std::stop_token Stop);
        // 원본 크기로 읽는다. 가까운 쪽을 견주느라 읽은 것은 잠시 기억해 다시 풀지 않는다.
        Page Read(int Index, std::stop_token Stop);
        // 고칠 장과 견줄 장을 모은다. 건드리지 않을 장이면 빈 값.
        std::optional<watermark::RepairTask> Gather(int Index, const Page& Source, bool Filling, std::stop_token Stop);
        watermark::RepairOutcome Repair(int Index, watermark::RepairTask Task, std::stop_token Stop);
        static int Chapter(const QList<int>& Starts, int Index);
        // 이보다 짧은 책은 다 배워도 되풀이되는지 알기 어려워, 가까운 장끼리 견주는 기존 방식을 함께 쓴다.
        static constexpr int StudyPages = 12;
    private:
        Page read(int Index, std::stop_token Stop);
        QList<watermark::Mark> marks(int Index, std::stop_token Stop);
        const std::shared_ptr<ImageBook> book_;
        const QList<int> starts_, lessons_;
        const int count_;
        std::mutex reading_; // rules_ 와 cache_. 압축 파일은 어차피 한 번에 하나씩 읽는다.
        Rules rules_;
        std::map<int, Page> cache_;
        std::map<int, QList<watermark::Mark>> learned_; // 화마다 따로 배운 표식. 다른 화의 판과 섞지 않는다.
        std::mutex stampMutex_;
        QHash<int, watermark::Pattern> stamps_;
    };
}
