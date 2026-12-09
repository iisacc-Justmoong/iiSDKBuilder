# 라이브러리와 애플리케이션 빌드 모드

iiSDKBuilder의 `application` 모드는 제품을 빌드하고 `App/`에 선언된 앱을
각각 컴파일한 뒤 하나의 제품 디렉터리로 패키징한다. 데스크톱에서는 그
디렉터리를 설치하는 설치 파일도 생성한다. 기존 manifest에 `mode`가 없으면
호환성을 위해 `application`으로 해석한다. 앱 트리의 발견과 충돌 처리 계약은
[제품 디렉터리와 하위 앱 빌드 계약](ApplicationTree.md)을 따른다.

`library` 모드는 제품의 루트 CMake 프로젝트에서 `src/`를 사용해 라이브러리나
프레임워크를 빌드하고 프로젝트의 CMake 설치 규칙을 키트 전용 prefix에
실행한다. 다른 SDK나 iiSDKCore를 자동으로 선택하거나 앱·설치 프로그램을
만들지 않는다. 선택된 툴체인과 target 및 cache는 유지하며, `src/`와 설치
규칙이 없는 프로젝트는 실패한다. CMake 설정과 설치 산출물의 존재 확인은
바이너리의 모든 ABI 또는 소비자 동작을 검증했다는 뜻이 아니다.
설치는 임시 prefix에 수행하며 CMake의 절대 `INSTALL DESTINATION`은 거부한다.
프로젝트가 직접 작성한 `install(CODE)`와 외부 명령의 임의 파일 접근까지
격리하는 샌드박스는 아니므로 신뢰할 수 있는 빌드 스크립트가 필요하다.

manifest의 `mode`는 `application` 또는 `library`이고, `project`에는 이름과
소스 경로 등 기존 `app`과 같은 CMake 프로젝트 정보를 지정한다. 기존 `app`
필드도 지원하지만 두 필드를 함께 지정할 수 없다. CLI의 `--mode`와
`--project`도 같은 계약을 사용한다. C++ `Request`와 Python 클라이언트가 읽는
manifest도 동일한 모드를 사용한다.
예를 들어 `iisdk-builder build --mode library --project /path/to/Module --platform host`는
별도의 `sdkRoot` 없이 모듈을 빌드한다. 기존 manifest의 `app` 필드는 유지되며
C++의 `Request::app`도 두 모드에서 프로젝트 기술자로 사용한다.

키트 보고서의 `steps`는 실제 실행한 구성·빌드·설치 명령뿐 아니라 제품의
`package`와 `installer` 명령도 순서대로 기록한다. 단계 수는 선택한 SDK와
패키징 정책에 따라 달라진다. 예를 들어 Core와 앱만 빌드하고 패키지와 설치
프로그램을 모두 만들면 세 Core 단계, 두 앱 빌드 단계와 두 패키징 단계가
보고된다. 사용자는 각 단계의 상태와 별도 패키징 결과를 함께 확인할 수 있다.

macOS 설치 파일은 제품 디렉터리 안의 앱들을 `/Applications/<제품명>/`에
설치하는 `.pkg`이다. 설치 파일은 빌드 산출물이며 사용자의 컴퓨터에 자동으로
설치하지 않는다. 패키지 식별자와 버전은 manifest에서 명시할 수 있으며,
버전 미지정 시 제품 CMake의 버전을 사용한다. 버전을 찾지 못하면 `0`으로
표시하고 보고서에 `unversioned`라고 남긴다. 식별자 미지정 시 로컬 개발용
`local.iisdkbuilder.<제품명>`을 사용하므로 정식 배포에서는 안정적인 제품별
식별자를 지정해야 한다. macOS 설치 파일은 미서명이며 배포 서명과 공증은
별도 절차이다.

Windows는 WiX 도구가 준비된 호스트에서 CPack의 `.msi`를 생성하고,
식별자로부터 재현 가능한 업그레이드 GUID를 만든다. MSI 버전은 세 숫자
구성요소로 정규화하며 넷째 구성요소나 범위 초과는 거부한다. Windows 제품의
`LICENSE` 또는 `LICENSE.txt`를 설치 파일에 사용한다. manifest의 `installer.vendor`로
게시자 표기를 지정할 수 있으며 생략 시 패키지 식별자를 사용한다. Linux는
제품 디렉터리를 담은 CPack STGZ 자체 압축 설치 파일을 생성한다. 두 경로의
실제 대상 운영체제 설치와 실행은 별도 검증이다.

manifest의 `installer.identifier`, `installer.version`, `installer.vendor`,
`installer.tool`은 각각 식별자, 버전, 게시자 표기, 패키징 도구를 선택한다.
도구를 생략하면 대상 호스트의 `pkgbuild` 또는 CMake와 함께 제공되는 `cpack`을
사용한다. 생성된 설치 파일 경로와 서명 상태는 보고서에서 확인한다.

Android는 앱별 미서명 APK를, iOS는 앱별 미서명 IPA를 보고한다. 기기 배포에는
플랫폼 서명과 iOS 프로비저닝이 필요하다. 시뮬레이터용 IPA는 실제 기기용
설치 파일이 아니다. WebAssembly는 웹 배포 산출물이며 운영체제 설치 파일을
만들지 않고 보고서에 `not_applicable_web`으로 표시한다. 보드·하드웨어 대상은
기존 명시적 배포 계약을 따른다.

빌드 보고서는 모드, 키트별 라이브러리 설치 prefix, 제품 패키지와 설치 파일을
구별한다. 설치 파일 생성에 실패하면 이전에 완성된 제품과 설치 파일을 보존한다.
중단된 이전 트랜잭션을 임의로 지우지 않는다. `IISDKBUILDER_PACKAGE=OFF`는
컴파일만 필요한 경우 패키지와 설치 파일 생성을 모두 생략한다. 필요한 도구가
없거나 패키징에 실패하면 성공으로 보고하지 않는다.
