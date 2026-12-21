#pragma once

// 본문 색인 v2 제품 전환(P6) 시험. tstIndex.cpp의 IndexTest 슬롯이 하나씩 부른다(시험 실행 파일은 hc_index_tests 하나).
// 픽스처는 모두 직접 만든 문장이다.
namespace hc::index::tests
{
    void ContentPropsIndex();
    void ContentPropsMeasure();
    void ContentMigration();            // hcko1 → v2 전환, 전환 뒤 content.db* 없음, 중간 종료 뒤 재개
    void ContentConcurrentSearch();     // 커밋·병합 중 동시 검색
    void ContentBuildResumeAfterMerge(); // 구축 중 기본 병합 뒤 중단 → 재시작해서 이어 완성
    void ContentLargeSnapshot();        // 근사 건수와 페이지 이어 받기(20만 행 초과, 생성 데이터)
    void ContentRelocateKeys();         // 이름 색인 키로 받는 이름 바꾸기·이동·삭제
    void ContentPreparationBudget();
    void ContentFormatChange();
    void ContentRtfText();              // .rtf를 텍스트 설정으로 RTF 추출기에 보냄(\uN?·\'hh 한글, 제어어 제외)
    void ContentWorkerReuse();
    void ContentKeyDebounce();          // 파일 단위 디바운스: 닫힌 변경 즉시, 쓰는 중이면 대기, 계속 바뀌는 파일은 상한마다, 굶주림 없음
    void ContentSharedBodies();         // 같은 내용 파일 여럿(참조 수)
    void ContentStatusCounts();         // 실패·잘림이 상태에 보임
    void ContentNameRebuildNoReads();   // 이름 색인 재구축 때 바뀌지 않은 파일은 열지 않음
    void ContentFolderSubtreeChanges();
    void ContentRestartReconcile();     // 꺼져 있던 동안의 변경을 재시작 뒤 Reconcile로 따라잡음
    void ContentCrashRestart();         // 커밋 중 강제 종료 뒤 재시작 일관성(자식 프로세스)
    void ContentCrashChild();           // 위 시험의 자식 쪽(환경 변수가 없으면 건너뜀)
    void SnippetWireAndText();
    void SnippetServer();
    void ContentPageWire();             // 근사 건수 꼬리 있음·없음 왕복
    void ContentNameRanks();            // 이름 색인 스냅샷의 일괄 순위(이름·경로·크기, 오름·내림, 델타 행)
    void ContentNameCandidates();       // 폴더 단위 후보 판정(Reconcile)이 행마다 경로를 만드는 판정과 같은 집합
    void ContentDataFiles();            // 데이터 폴더 정리 규칙과 설정 검증
    void ContentDefenderStatus();       // Defender 상태 조회(일반 권한), 예외 목록은 일반 권한으로 읽히지 않음
    // 로컬 전용 그림자 비교 실측(환경 변수가 없으면 건너뜀). 표본 팩 또는 이미 만든 D: 색인에 질의 세트를 돌려 불일치 수만 적는다.
    void ContentShadowMeasure();
    // 로컬 전용 증분 갱신 실측(HC_CONTENT_UPDATE_PACK이 없으면 건너뜀): 표본 팩으로 구축한 뒤 파일 N개의 내용을 바꿔 파일당 색인 CPU를 잰다.
    void ContentUpdateMeasure();
    // 로컬 전용 상시 메모리 내역(HC_CONTENT_MEMORY_DATA=<색인 폴더>): 엔진(VolumeStore)만 열었을 때의 사설 메모리 증가분.
    void ContentMemoryMeasure();
    // 로컬 전용 일괄 순위 실측(HC_CONTENT_RANK_DATA=<색인 폴더>|<루트>): 후보 수별 순위 콜백 시간(두 길)과 두 길의 순서 일치.
    void ContentRankMeasure();
    // 로컬 전용 변경 반영 지연 실측(HC_INDEX_LATENCY_PIPE·HC_INDEX_LATENCY_DIR·HC_INDEX_LATENCY_OUT이 없으면 건너뜀).
    // 떠 있는 hc-indexd에 파이프로 묻고, 자기 소유 폴더에서 만들기·고치기·이름 바꾸기·지우기 뒤 이름·본문 검색에 보일 때까지를 잰다.
    // 결과 파일에는 집계와 시간 표본만 쓴다(경로·검색 결과 없음).
    void IndexLatencyMeasure();
}
