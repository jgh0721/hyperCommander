#pragma once
#include <QHash>
#include <string_view>
#include <vector>

namespace hc::columns
{
    // 조회 경로(UTF-8) → 행 번호. 경로 문자열은 담지 않고 해시 → 마지막 행, 행 → 같은 해시의 앞 행만 둔다.
    // 300만 행의 평면 목록에서 경로 사본을 키로 둔 해시는 1 GB였고, 행이 붙을 때마다 새로 만들어 UI가 초 단위로 멈췄다.
    // 행은 0부터 차례로 붙인다. 해시가 같은 다른 경로가 섞일 수 있으므로 호출부가 행의 실제 경로로 다시 확인한다.
    // '/'와 '\'는 같은 구분자로 센다(QDir::toNativeSeparators로 만든 경로와 원본 경로가 같은 해시가 된다).
    class PathRowIndex
    {
    public:
        static quint64 Hash(std::string_view Utf8)
        {
            quint64 Value = 14695981039346656037ULL;
            for (const char Byte : Utf8) { Value ^= quint8(Byte == '/' ? '\\' : Byte); Value *= 1099511628211ULL; }
            return Value;
        }
        void Clear(std::size_t Reserve = 0)
        {
            heads_.clear(); next_.clear(); count_ = 0;
            if (Reserve) { heads_.reserve(qsizetype(Reserve)); next_.reserve(Reserve); }
        }
        // 다음 행(Count())을 붙인다. 경로가 없는 행(상위 폴더 · 가상 항목)은 Path를 비워 자리만 차지한다.
        void Append(std::string_view Path)
        {
            next_.push_back(-1);
            if (!Path.empty()) {
                auto& Head = heads_[Hash(Path)];
                next_.back() = Head - 1;
                Head = count_ + 1;   // 0은 "없음"이다(QHash가 새 값을 0으로 만든다).
            }
            ++count_;
        }
        int Count() const { return count_; }
        // 같은 해시의 행을 뒤에서부터 돌려준다.
        template<class Visit> void ForEach(std::string_view Path, Visit&& Callback) const
        {
            for (int Row = heads_.value(Hash(Path)) - 1; Row >= 0 && Row < count_; Row = next_[std::size_t(Row)]) Callback(Row);
        }
    private:
        QHash<quint64, int> heads_;
        std::vector<int> next_;
        int count_ = 0;
    };
}
