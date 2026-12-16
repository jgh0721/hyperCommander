Lua API
====================

규칙에서는 승인한 폴더의 파일을 읽고 계획을 만듭니다. 목적지는 상대 경로로 씁니다.
수동에서는 현재 패널을 사용하며 변경 권한은 실행마다 선택합니다.

**hc.meta.read**

   ``hc.meta.read(f)`` → ``table`` · 수동 · 규칙

   파일의 정규화한 메타데이터를 읽습니다.

   f · 순회에서 받은 파일. 다중값은 배열이고 날짜는 ISO 형식입니다.

   .. code-block:: lua

      local m = hc.meta.read(f)

**hc.meta.readMany**

   ``hc.meta.readMany(items, cursor?)`` → ``table`` · 수동 · 규칙

   여러 파일을 한 페이지씩 읽습니다.

   items · 파일 배열 / cursor · 이전 페이지의 next. 같은 배열을 전달합니다.

   .. code-block:: lua

      local page = hc.meta.readMany({f})

**hc.meta.raw**

   ``hc.meta.raw(f)`` → ``table`` · 수동 · 규칙

   원본 키와 값을 배열로 읽습니다.

   f · 순회한 파일. 각 원소에 key와 values가 있습니다.

   .. code-block:: lua

      local keys = hc.meta.raw(f)

**hc.fs.walk**

   ``hc.fs.walk(root, opt?)`` → ``function`` · 수동 · 규칙

   승인한 폴더를 순회합니다.

   root · hc.args.source 또는 승인 폴더 / opt · recurse로 하위 폴더를 포함합니다.

   .. code-block:: lua

      for f in hc.fs.walk(hc.args.source) do hc.log(f.name) end

**hc.fs.companions**

   ``hc.fs.companions(f)`` → ``table`` · 수동 · 규칙

   딸린 파일 목록을 읽습니다.

   f · 순회한 파일 또는 수동 선택 핸들

   .. code-block:: lua

      local files = hc.fs.companions(f)

**hc.path.sanitize**

   ``hc.path.sanitize(value)`` → ``string`` · 수동 · 규칙

   파일 이름으로 쓸 수 없는 문자를 바꿉니다.

   value · 경로 한 조각

   .. code-block:: lua

      local safe = hc.path.sanitize(f.name)

**hc.path.join**

   ``hc.path.join(...)`` → ``string`` · 수동 · 규칙

   경로 조각을 슬래시로 연결합니다.

   ... · 경로 조각. 계획의 목적지는 상대 경로입니다.

   .. code-block:: lua

      local dest = hc.path.join('Music', f.name)

**hc.path.expand**

   ``hc.path.expand(pattern, values)`` → ``string`` · 수동 · 규칙

   경로 토큰을 값으로 치환합니다.

   pattern · 경로 서식 / values · 토큰별 값. 00은 두 자리 숫자입니다.

   .. code-block:: lua

      local dest = hc.path.expand('{n:00}/{file}', {n=1,file=f.name})

**hc.path.splitExt**

   ``hc.path.splitExt(path)`` → ``string, string`` · 수동 · 규칙

   확장자를 분리합니다.

   path · 파일 이름 또는 경로

   .. code-block:: lua

      local stem, ext = hc.path.splitExt(f.name)

**hc.wdx**

   ``hc.wdx(name)`` → ``Wdx`` · 수동 · 규칙

   승인된 WDX 공급자를 선택합니다.

   name · 플러그인 이름

   .. code-block:: lua

      local provider = hc.wdx('Media')

**wdx:get**

   ``wdx:get(f, field)`` → ``any`` · 수동 · 규칙

   WDX 열 값을 조회합니다.

   f · 파일 / field · 공급자 열 이름 또는 ID

   .. code-block:: lua

      local value = hc.wdx('Media'):get(f, 'Title')

**hc.log**

   ``hc.log(text)`` → ``boolean`` · 수동 · 규칙

   출력 탭에 메시지를 표시합니다.

   text · 출력할 문자열. 민감한 내용은 넣지 마세요.

   .. code-block:: lua

      hc.log('검사 완료')

**hc.plan.new**

   ``hc.plan.new(opt?)`` → ``Plan`` · 규칙

   새 실행 계획을 만듭니다.

   opt · 이름과 규칙 화면에서 승인한 충돌 정책. 실행마다 한 번 생성합니다.

   .. code-block:: lua

      local plan = hc.plan.new()

**plan:move**

   ``plan:move(src, dest, opt?)`` → ``Plan`` · 규칙

   계획에 이동 작업을 기록합니다.

   src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.

   .. code-block:: lua

      plan:move(f, f.name)

**plan:copy**

   ``plan:copy(src, dest, opt?)`` → ``Plan`` · 규칙

   계획에 복사 작업을 기록합니다.

   src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.

   .. code-block:: lua

      plan:copy(f, f.name)

**plan:rename**

   ``plan:rename(src, dest, opt?)`` → ``Plan`` · 규칙

   계획에 이름 바꾸기 작업을 기록합니다.

   src · 순회한 원본 파일 / dest · 대상 폴더 아래 상대 경로 / opt · 규칙 화면에서 승인한 충돌 정책과 같아야 합니다.

   .. code-block:: lua

      plan:rename(f, f.name)

**plan:setTags**

   ``plan:setTags(f, fields)`` → ``Plan`` · 규칙

   바뀐 태그 필드만 기록합니다.

   f · 파일 / fields · 필드 이름과 새 값. 빈 배열은 삭제입니다.

   .. code-block:: lua

      plan:setTags(f, {title='봄'})

**plan:skip**

   ``plan:skip(f, reason)`` → ``Plan`` · 규칙

   건너뛸 이유를 남깁니다.

   f · 파일 / reason · 사유

   .. code-block:: lua

      plan:skip(f, '태그 없음')

**plan:note**

   ``plan:note(text)`` → ``Plan`` · 규칙

   계획에 설명을 추가합니다.

   text · 메모

   .. code-block:: lua

      plan:note('음악 파일')

**plan:append**

   ``plan:append(batch)`` → ``boolean`` · 규칙

   현재 순번의 동작 묶음을 추가합니다.

   batch · run, seq, items가 있는 표. seq는 1부터 순서대로 증가합니다.

   .. code-block:: lua

      plan:append({run=plan.run,seq=1,items={{action='note',value='메모'}}})

**plan:commit**

   ``plan:commit()`` → ``string`` · 규칙

   계획을 봉인하고 핸들을 반환합니다.

   실제 변경은 미리보기 확인 후에만 진행됩니다.

   .. code-block:: lua

      return plan:commit()

**hc.capture**

   ``hc.capture()`` → ``table`` · 수동

   현재 탭과 선택을 기록합니다.

   반환된 핸들은 이 실행에서만 유효합니다.

   .. code-block:: lua

      hc.capture()

**hc.invoke**

   ``hc.invoke(context, command, parameters?)`` → ``string`` · 수동

   허용한 명령을 실행합니다.

   context · 탭 핸들 / command · 명령 ID / parameters · 인자 표

   .. code-block:: lua

      hc.invoke(context, command, parameters)

**hc.release**

   ``hc.release(handle)`` → ``boolean`` · 수동

   핸들을 해제합니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.release(handle)

**hc.call**

   ``hc.call(method, args?)`` → ``table`` · 수동

   호스트에 요청하고 성공 여부와 결과를 받습니다.

   method · 메서드 이름 / args · 인자 표

   .. code-block:: lua

      hc.call(method, args)

**hc.request**

   ``hc.request(method, args?)`` → ``any`` · 수동

   요청에 실패하면 오류를 냅니다.

   method · 메서드 이름 / args · 인자 표

   .. code-block:: lua

      hc.request(method, args)

**hc.sleep**

   ``hc.sleep(ms)`` → ``nil`` · 수동

   지정한 시간 동안 기다립니다.

   ms · 0에서 1000 사이의 밀리초

   .. code-block:: lua

      hc.sleep(ms)

**hc.job.await**

   ``hc.job.await(handle)`` → ``any`` · 수동

   작업이 끝날 때까지 기다립니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.job.await(handle)

**hc.job.poll**

   ``hc.job.poll(handle)`` → ``table`` · 수동

   작업 진행 상황을 확인합니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.job.poll(handle)

**hc.job.cancel**

   ``hc.job.cancel(handle)`` → ``boolean`` · 수동

   작업 취소를 요청합니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.job.cancel(handle)

**hc.job.snapshot**

   ``hc.job.snapshot(handle)`` → ``table`` · 수동

   작업 상태를 읽습니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.job.snapshot(handle)

**hc.workspace.snapshot**

   ``hc.workspace.snapshot()`` → ``table`` · 수동

   작업 공간 상태를 읽습니다.

   인수 없음

   .. code-block:: lua

      hc.workspace.snapshot()

**hc.viewer.open**

   ``hc.viewer.open(resource)`` → ``string`` · 수동

   선택한 항목의 뷰어를 엽니다.

   resource · 선택 항목 핸들

   .. code-block:: lua

      hc.viewer.open(resource)

**hc.viewer.snapshot**

   ``hc.viewer.snapshot(handle)`` → ``table`` · 수동

   뷰어 상태를 읽습니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.viewer.snapshot(handle)

**hc.viewer.execute**

   ``hc.viewer.execute(handle, command)`` → ``boolean`` · 수동

   뷰어 명령을 실행합니다.

   handle · 뷰어 핸들 / command · 명령

   .. code-block:: lua

      hc.viewer.execute(handle, command)

**hc.viewer.close**

   ``hc.viewer.close(handle)`` → ``boolean`` · 수동

   뷰어를 닫습니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.viewer.close(handle)

**hc.events.subscribe**

   ``hc.events.subscribe(event)`` → ``string`` · 수동

   이벤트를 구독합니다.

   event · 이벤트 이름

   .. code-block:: lua

      hc.events.subscribe(event)

**hc.events.poll**

   ``hc.events.poll(handle)`` → ``table`` · 수동

   구독한 이벤트를 가져옵니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.events.poll(handle)

**hc.events.unsubscribe**

   ``hc.events.unsubscribe(handle)`` → ``boolean`` · 수동

   이벤트 구독을 해제합니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.events.unsubscribe(handle)

**hc.fs.resource**

   ``hc.fs.resource(handle)`` → ``table`` · 수동

   선택한 항목의 공급자와 키를 읽습니다.

   handle · 이 실행에서 받은 핸들

   .. code-block:: lua

      hc.fs.resource(handle)

**hc.selection.snapshot**

   ``hc.selection.snapshot()`` → ``table`` · 수동

   현재 선택을 읽습니다.

   인수 없음

   .. code-block:: lua

      hc.selection.snapshot()

**hc.commands.invoke**

   ``hc.commands.invoke(context, command, parameters?)`` → ``string`` · 수동

   명령을 실행합니다.

   context · 탭 핸들 / command · 명령 ID / parameters · 인자 표

   .. code-block:: lua

      hc.commands.invoke(context, command, parameters)

**hc.fs.move**

   ``hc.fs.move(context, parameters?)`` → ``string`` · 수동

   파일 이동 명령을 바로 실행합니다.

   context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.

   .. code-block:: lua

      hc.fs.move(context, parameters)

**hc.fs.copy**

   ``hc.fs.copy(context, parameters?)`` → ``string`` · 수동

   파일 복사 명령을 바로 실행합니다.

   context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.

   .. code-block:: lua

      hc.fs.copy(context, parameters)

**hc.fs.rename**

   ``hc.fs.rename(context, parameters?)`` → ``string`` · 수동

   파일 이름 변경 명령을 바로 실행합니다.

   context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.

   .. code-block:: lua

      hc.fs.rename(context, parameters)

**hc.fs.mkdir**

   ``hc.fs.mkdir(context, parameters?)`` → ``string`` · 수동

   파일 폴더 생성 명령을 바로 실행합니다.

   context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.

   .. code-block:: lua

      hc.fs.mkdir(context, parameters)

**hc.fs.delete**

   ``hc.fs.delete(context, parameters?)`` → ``string`` · 수동

   파일 삭제 명령을 바로 실행합니다.

   context · 탭 핸들 / parameters · 명령 인자. 파일 변경을 허용해야 합니다.

   .. code-block:: lua

      hc.fs.delete(context, parameters)
