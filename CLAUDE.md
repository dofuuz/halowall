- 작업 전반
  - 계획이나 작업을 실행하기 전, 모호한 부분이나 정보가 필요한 부분은 사용자에게 충분히 질의한 후 진행
  - 작업을 실행하기 전, 도구 설치나 환경 설정이 유용한 경우 가상환경에 설치하고, 여의치 않은 경우 사용자에게 설치를 요청
  - 사용자에게 질문을 하거나 보고를 하는 경우, 한국어로 보고

- 작업 환경
  - MSVC(VS 2022 Community)는 설치되어 있으나 PATH에 포함되어 있지 않음
    - vswhere로 탐색하지 말고, 아래 배치 파일을 실행해 환경을 설정한 같은 cmd 세션에서 빌드 명령(cl, cmake 등)을 실행
    - `"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"`
