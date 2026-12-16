---@meta
-- Generated from commonLibs/scripting/scriptCatalog.hpp.
---@class Plan
local plan = {}
---@class Wdx
local wdx = {}
hc = {args={source='source'}}
hc.meta = {}

---파일의 정규화한 메타데이터를 읽습니다. (수동 · 규칙)
---f · 순회에서 받은 파일. 다중값은 배열이고 날짜는 ISO 형식입니다.
---` local m = hc.meta.read(f) `
---@param f any
---@return table
function hc.meta.read(f) end

---여러 파일을 한 페이지씩 읽습니다. (수동 · 규칙)
---items · 파일 배열 / cursor · 이전 페이지의 next. 같은 배열을 전달합니다.
---` local page = hc.meta.readMany({f}) `
---@param items any
---@param cursor? any
---@return table
function hc.meta.readMany(items, cursor) end

---원본 키와 값을 배열로 읽습니다. (수동 · 규칙)
---f · 순회한 파일. 각 원소에 key와 values가 있습니다.
---` local keys = hc.meta.raw(f) `
---@param f any
---@return table
function hc.meta.raw(f) end
hc.fs = {}

---승인한 폴더를 순회합니다. (수동 · 규칙)
---root · hc.args.source 또는 승인 폴더 / opt · recurse로 하위 폴더를 포함합니다.
---` for f in hc.fs.walk(hc.args.source) do hc.log(f.name) end `
---@param root any
---@param opt? any
---@return function
function hc.fs.walk(root, opt) end

---딸린 파일 목록을 읽습니다. (수동 · 규칙)
---f · 순회한 파일 또는 수동 선택 핸들
---` local files = hc.fs.companions(f) `
---@param f any
---@return table
function hc.fs.companions(f) end
hc.path = {}

---파일 이름으로 쓸 수 없는 문자를 바꿉니다. (수동 · 규칙)
---value · 경로 한 조각
---` local safe = hc.path.sanitize(f.name) `
---@param value any
---@return string
function hc.path.sanitize(value) end

---경로 조각을 슬래시로 연결합니다. (수동 · 규칙)
---... · 경로 조각. 계획의 목적지는 상대 경로입니다.
---` local dest = hc.path.join('Music', f.name) `
---@vararg string
---@return string
function hc.path.join(...) end

---경로 토큰을 값으로 치환합니다. (수동 · 규칙)
---pattern · 경로 서식 / values · 토큰별 값. 00은 두 자리 숫자입니다.
---` local dest = hc.path.expand('{n:00}/{file}', {n=1,file=f.name}) `
---@param pattern any
---@param values any
---@return string
function hc.path.expand(pattern, values) end

---확장자를 분리합니다. (수동 · 규칙)
---path · 파일 이름 또는 경로
---` local stem, ext = hc.path.splitExt(f.name) `
---@param path any
---@return string, string
function hc.path.splitExt(path) end

---승인된 WDX 공급자를 선택합니다. (수동 · 규칙)
---name · 플러그인 이름
---` local provider = hc.wdx('Media') `
---@param name any
---@return Wdx
function hc.wdx(name) end

---WDX 열 값을 조회합니다. (수동 · 규칙)
---f · 파일 / field · 공급자 열 이름 또는 ID
---` local value = hc.wdx('Media'):get(f, 'Title') `
---@param f any
---@param field any
---@return any
function wdx:get(f, field) end

---출력 탭에 메시지를 표시합니다. (수동 · 규칙)
---text · 출력할 문자열. 민감한 내용은 넣지 마세요.
---` hc.log('검사 완료') `
---@param text any
---@return boolean
function hc.log(text) end
hc.plan = {}

---새 실행 계획을 만듭니다. (규칙)
---opt · 이름과 규칙 화면에서 승인한 충돌 정책. 실행마다 한 번 생성합니다.
---` local plan = hc.plan.new() `
---@param opt? any
---@return Plan
function hc.plan.new(opt) end

---계획에 이동 작업을 기록합니다. (규칙)
---src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.
---` plan:move(f, f.name) `
---@param src any
---@param dest any
---@param opt? any
---@return Plan
function plan:move(src, dest, opt) end

---계획에 복사 작업을 기록합니다. (규칙)
---src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.
---` plan:copy(f, f.name) `
---@param src any
---@param dest any
---@param opt? any
---@return Plan
function plan:copy(src, dest, opt) end

---계획에 이름 바꾸기 작업을 기록합니다. (규칙)
---src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.
---` plan:rename(f, f.name) `
---@param src any
---@param dest any
---@param opt? any
---@return Plan
function plan:rename(src, dest, opt) end

---바뀐 태그 필드만 기록합니다. (규칙)
---f · 파일 / fields · 필드 이름과 새 값. 빈 배열은 삭제입니다.
---` plan:setTags(f, {title='봄'}) `
---@param f any
---@param fields any
---@return Plan
function plan:setTags(f, fields) end

---건너뛸 이유를 남깁니다. (규칙)
---f · 파일 / reason · 사유
---` plan:skip(f, '태그 없음') `
---@param f any
---@param reason any
---@return Plan
function plan:skip(f, reason) end

---계획에 설명을 추가합니다. (규칙)
---text · 메모
---` plan:note('음악 파일') `
---@param text any
---@return Plan
function plan:note(text) end

---현재 순번의 동작 묶음을 추가합니다. (규칙)
---batch · run, seq, items가 있는 표. seq는 1부터 순서대로 증가합니다.
---` plan:append({run=plan.run,seq=1,items={{action='note',value='메모'}}}) `
---@param batch any
---@return boolean
function plan:append(batch) end

---계획을 봉인하고 핸들을 반환합니다. (규칙)
---실제 변경은 미리보기 확인 후에만 진행됩니다.
---` return plan:commit() `
---@return string
function plan:commit() end

---현재 탭과 선택을 기록합니다. (수동)
---반환된 핸들은 이 실행에서만 유효합니다.
---` hc.capture() `
---@return table
function hc.capture() end

---허용한 명령을 실행합니다. (수동)
---context · 탭 핸들 / command · 명령 ID / parameters · 인자 표
---` hc.invoke(context, command, parameters) `
---@param context any
---@param command any
---@param parameters? any
---@return string
function hc.invoke(context, command, parameters) end

---핸들을 해제합니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.release(handle) `
---@param handle any
---@return boolean
function hc.release(handle) end

---호스트에 요청하고 성공 여부와 결과를 받습니다. (수동)
---method · 메서드 이름 / args · 인자 표
---` hc.call(method, args) `
---@param method any
---@param args? any
---@return table
function hc.call(method, args) end

---요청에 실패하면 오류를 냅니다. (수동)
---method · 메서드 이름 / args · 인자 표
---` hc.request(method, args) `
---@param method any
---@param args? any
---@return any
function hc.request(method, args) end

---지정한 시간 동안 기다립니다. (수동)
---ms · 0에서 1000 사이의 밀리초
---` hc.sleep(ms) `
---@param ms any
---@return nil
function hc.sleep(ms) end
hc.job = {}

---작업이 끝날 때까지 기다립니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.job.await(handle) `
---@param handle any
---@return any
function hc.job.await(handle) end

---작업 진행 상황을 확인합니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.job.poll(handle) `
---@param handle any
---@return table
function hc.job.poll(handle) end

---작업 취소를 요청합니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.job.cancel(handle) `
---@param handle any
---@return boolean
function hc.job.cancel(handle) end

---작업 상태를 읽습니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.job.snapshot(handle) `
---@param handle any
---@return table
function hc.job.snapshot(handle) end
hc.workspace = {}

---작업 공간 상태를 읽습니다. (수동)
---인수 없음
---` hc.workspace.snapshot() `
---@return table
function hc.workspace.snapshot() end
hc.viewer = {}

---선택한 항목의 뷰어를 엽니다. (수동)
---resource · 선택 항목 핸들
---` hc.viewer.open(resource) `
---@param resource any
---@return string
function hc.viewer.open(resource) end

---뷰어 상태를 읽습니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.viewer.snapshot(handle) `
---@param handle any
---@return table
function hc.viewer.snapshot(handle) end

---뷰어 명령을 실행합니다. (수동)
---handle · 뷰어 핸들 / command · 명령
---` hc.viewer.execute(handle, command) `
---@param handle any
---@param command any
---@return boolean
function hc.viewer.execute(handle, command) end

---뷰어를 닫습니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.viewer.close(handle) `
---@param handle any
---@return boolean
function hc.viewer.close(handle) end
hc.events = {}

---이벤트를 구독합니다. (수동)
---event · 이벤트 이름
---` hc.events.subscribe(event) `
---@param event any
---@return string
function hc.events.subscribe(event) end

---구독한 이벤트를 가져옵니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.events.poll(handle) `
---@param handle any
---@return table
function hc.events.poll(handle) end

---이벤트 구독을 해제합니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.events.unsubscribe(handle) `
---@param handle any
---@return boolean
function hc.events.unsubscribe(handle) end

---선택한 항목의 공급자와 키를 읽습니다. (수동)
---handle · 이 실행에서 받은 핸들
---` hc.fs.resource(handle) `
---@param handle any
---@return table
function hc.fs.resource(handle) end
hc.selection = {}

---현재 선택을 읽습니다. (수동)
---인수 없음
---` hc.selection.snapshot() `
---@return table
function hc.selection.snapshot() end
hc.commands = {}

---명령을 실행합니다. (수동)
---context · 탭 핸들 / command · 명령 ID / parameters · 인자 표
---` hc.commands.invoke(context, command, parameters) `
---@param context any
---@param command any
---@param parameters? any
---@return string
function hc.commands.invoke(context, command, parameters) end

---파일 이동 명령을 바로 실행합니다. (수동)
---context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.
---` hc.fs.move(context, parameters) `
---@param context any
---@param parameters? any
---@return string
function hc.fs.move(context, parameters) end

---파일 복사 명령을 바로 실행합니다. (수동)
---context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.
---` hc.fs.copy(context, parameters) `
---@param context any
---@param parameters? any
---@return string
function hc.fs.copy(context, parameters) end

---파일 이름 변경 명령을 바로 실행합니다. (수동)
---context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.
---` hc.fs.rename(context, parameters) `
---@param context any
---@param parameters? any
---@return string
function hc.fs.rename(context, parameters) end

---파일 폴더 생성 명령을 바로 실행합니다. (수동)
---context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.
---` hc.fs.mkdir(context, parameters) `
---@param context any
---@param parameters? any
---@return string
function hc.fs.mkdir(context, parameters) end

---파일 삭제 명령을 바로 실행합니다. (수동)
---context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.
---` hc.fs.delete(context, parameters) `
---@param context any
---@param parameters? any
---@return string
function hc.fs.delete(context, parameters) end

hc.jobs = hc.job
