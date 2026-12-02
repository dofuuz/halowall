## 작업 규칙
- 모호한 부분이나 추가 정보가 필요한 부분은 사용자에게 충분희 질의한 후 계획을 수립하고 작업을 진행.
	- 사소하고 되돌리기 쉬운 결정은 가정하고 진행하되, 보고시 가정을 밝힌다.
- 유용한 개발 도구는 가상 환경(venv 등)에 자동으로 설치하고 의존성 파일에 기록한다.
	- 전역 설치, 관리자 권한, 시스템 설정 변경 등이 필요하면 직접 하지 않고 사용자에게 요청.
- 사용자에게 질의, 요청, 결과 보고시에는 한국어로 한다. 코드 식별자, 명령어, 오류 메시지 원문은 번역하지 않는다.

## 편집 규칙 (Windows)
- Windows 경로도 슬래시 표기를 사용한다. (`../work/project/` 등) escaping 실수를 줄이고, 타 플랫폼에서 호환성을 유지하기 위함이다.
	- 예외: cmd.exe 내장 명령, 레지스트리 경로, UNC 경로 등 역슬래시가 필요한 경우.
- 역슬래시를 써야 한다면
	- raw string을 활용 (`r'path\example'`)하거나 적절히 escaping (`"path\\example"`)
	- 끝난 뒤 제어 문자(`\r`, `\b`, `\n` 등)가 들어갔는지 확인 (예: `grep -nP '[\x00-\x08\x0b\x0c\x0e-\x1f]|\r(?!$)' 파일`)
- 줄바꿈: 저장소는 LF, 작업 폴더는 `core.autocrlf=true`에 따라 CRLF.
	- WSL 환경은 작업 경로로 판단한다.
		- Linux 파일 시스템(`/home/user/work/` 등): LF 유지.
		- Windows 파일 시스템(`/mnt/c/work/` 등): autocrlf를 저장소 단위로 켠다.
		  Windows git이 만든 CRLF 파일을 WSL git이 전부 변경된 것으로 인식하는 것을 막기 위함이다.
	- diff에 줄바꿈 노이즈가 많다면 git diff --ignore-cr-at-eol, --ignore-space-at-eol 을 활용한다.
	- .sh, .bat 파일 등 특정한 line ending이 필요한 경우 .gitattributes 사용하여 관리한다.
	- 줄바꿈이 섞여도 실제로 문제가 되는 경우가 아니라면 무시하고 작업을 이어간다.
	- 줄바꿈 수정이 필요한 경우 직접 바이트를 고치지 않고 dos2unix/unix2dos로 파일 전체를 변환한다.
	- 치환/검색 패턴에 `\r\n`이나 `\n`을 가정하지 않고 `\r?\n` 처럼 양쪽을 허용.
- 코드 작성시 바이너리 파일을 텍스트 모드로 열지 않도록 주의. (`open('filename.bin', 'rb')`)
- 텍스트 파일은 `encoding='utf-8'`을 명시한다 (한국어 Windows 기본값은 cp949)

## 작업 환경
- MSVC(VS 2022 Community)는 설치되어 있으나 PATH에 포함되어 있지 않음
  - vswhere로 탐색하지 말고, 아래 배치 파일을 실행해 환경을 설정한 같은 cmd 세션에서 빌드 명령(cl, cmake 등)을 실행
  - `"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"`
- 작업 중 사용자가 실행한 HaloWall을 종료해도 무관함.
