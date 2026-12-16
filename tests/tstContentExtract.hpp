#pragma once

// 본문 색인 v2 추출 파이프라인(P4) 시험. tstIndex.cpp의 IndexTest 슬롯이 하나씩 부른다(시험 실행 파일은 hc_index_tests 하나).
namespace hc::index::tests
{
    void ContentSniff();
    void ContentExtractLegacy();
    void ContentExtractMalformed();
    void ContentWorkerCrash();
    void ContentTruncate();
    // 추출 워커 주 토큰의 격리(낮은 무결성·Administrators deny-only·특권 없음·restricted SID 없음). 상승 여부와 상관없이 같아야 한다.
    void ContentWorkerToken();
    void ContentTagRanges();
    // HC_EXTRACT_MEASURE(매니페스트 TSV)가 있을 때만 도는 로컬 실측. 경로·본문은 남기지 않고 집계만 쓴다.
    void ContentExtractMeasure();
}
