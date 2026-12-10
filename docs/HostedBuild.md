# GitHub 호스티드 빌드 검사

이 저장소의 푸시는 GitHub 호스티드 러너 `ubuntu-latest`와 `windows-latest`에서 각각 한 번씩 구성·빌드·테스트를 실행한다. 같은 파일 `.github/workflows/build-test.yml`은 `workflow_call`로 다른 iiSDK C++ 저장소가 호출하는 재사용 워크플로이다. 호출 쪽은 OS 매트릭스를 다시 두지 않는다. self-hosted 러너는 사용하지 않는다.

워크플로 동시성 그룹은 호출한 저장소와 ref이다. 같은 ref에 새 푸시가 오면 진행 중인 실행을 취소한다. 매트릭스는 `fail-fast: false`이다. 한 OS의 실패가 다른 OS 실행을 중단하지 않는다.

## 호출 예

iiSDKCore는 iiSDK 의존성이 없는 tier 0이다. 호출 워크플로는 다음으로 충분하다.

```yaml
name: Build test
on:
  push:
jobs:
  build-test:
    uses: iisacc-Justmoong/iiSDKBuilder/.github/workflows/build-test.yml@main
    with:
      build_type: Release
      build_tests: true
```

의존 모듈이 있으면 `dependencies`에 설치 순서대로 한 줄에 하나씩 적는다. `@ref`를 생략하면 그 저장소의 기본 브랜치를 받는다. `--` 뒤는 그 의존성만의 CMake 구성 인수이다.

```yaml
name: Build test
on:
  push:
jobs:
  build-test:
    uses: iisacc-Justmoong/iiSDKBuilder/.github/workflows/build-test.yml@main
    with:
      build_type: Release
      build_tests: true
      apt_packages: pkg-config
      choco_packages: nuget
      cmake_args: -DIISDKBUILDER_CORE_SOURCE_DIR=@dep:iiSDKCore@
      dependencies: |
        iisacc-Justmoong/iiSDKCore@master -- -DBUILD_TESTING=OFF -DIISDKCORE_BUILD_EXAMPLES=OFF
        iisacc-Justmoong/iiFileProvider@master -- -DBUILD_TESTING=OFF -DIIFILEPROVIDER_BUILD_QT_API=OFF -DIIFILEPROVIDER_USE_BUNDLED_SQLITE=ON
```

`@dep:모듈이름@`은 그 의존성 소스 체크아웃의 절대 경로로 바뀐다. 한 줄에 여러 의존성을 적을 때는 항목 사이를 ` || `로 구분할 수도 있다.

## 입력

- `build_type`: 기본값은 `Release`이며 CMake 빌드 형식이다.
- `build_tests`: 기본값은 `true`이며 대상의 CTest를 실행한다. `false`이면 빌드만 한다.
- `cmake_args`: 대상 CMake 구성에 추가할 인수이다.
- `apt_packages`: Ubuntu에 추가할 공백 구분 패키지이다.
- `choco_packages`: Windows에 추가할 공백 구분 패키지이다.
- `dependencies`: 대상보다 먼저 빌드할 iiSDK 저장소 목록이다.

Linux 기본 컴파일러는 시스템의 GCC이다. Ninja와 CMake 3.31 이상을 함께 설치한다. Ubuntu Clang 18은 `__cpp_concepts`를 201907로 보고, libstdc++의 `<expected>`는 202002 이상을 요구하므로 그 Clang으로는 `std::expected`를 쓰는 iiSDKCore가 컴파일되지 않는다. Clang과 `clang-scan-deps`는 항상 설치한다. 호출자가 `-DCMAKE_CXX_COMPILER=clang++`를 넘기고 표준 라이브러리가 그 Clang을 받아들이면 그 컴파일러가 우선하며, 이때 CMake 모듈 스캔은 `clang-scan-deps`를 사용한다. Windows는 Visual Studio의 `vcvars64` 개발자 환경에서 MSVC와 Ninja를 사용한다. CMake 모듈 스캔은 MSVC의 의존성 스캐너를 사용하며 `clang-scan-deps`를 요구하지 않는다.

컴파일러 캐시는 Linux에서 ccache, Windows에서 sccache이다. 캐시 디렉터리는 대상 프로젝트의 `build/.ccache`와 `build/.sccache`이다.

테스트가 실패하면 `project/build/Testing`의 CTest 로그를 아티팩트 `test-logs-<os>`로 올린다.

## 의존성이 찾아지는 방식

의존성 소스와 다운로드 도구는 각 실행이 소유하는 `resources/.hosted-input-*/` 아래에 둔다. 의존성 설치 접두어는 대상 프로젝트의 `build/.hosted-install-*/`에 두고 `CMAKE_PREFIX_PATH`에 순서대로 전달한다. 두 임시 디렉터리는 실행이 끝나거나 실패하면 정리한다. 기존 홈 디렉터리와 프로젝트의 형제 디렉터리는 덮어쓰거나 삭제하지 않는다.

체크아웃에서 자동 줄바꿈 변환을 비활성화해 Windows에서도 고정된 의존성 파일의 해시가 바뀌지 않게 한다. 각 저장소는 고유한 모듈 이름을 사용해야 하며 경로 탐색이나 중복 이름은 거부한다. 기존 체크아웃을 대체하지 않는다. 소스 경로가 필요한 iiSDKBuilder의 Core 의존성은 `@dep:iiSDKCore@`로 명시한다. HLS·임베디드 계약 검사는 명시된 Core 체크아웃을 기준으로 SDK 루트를 찾으며 독립 프로젝트 검사용 합성 입력은 `resources/independent-projects/`에 포함한다. 오래된 상대 경로에 설치본을 암묵적으로 연결하지 않는다.

의존성 줄에 `-DBUILD_TESTING`이 없으면 의존성 테스트는 끈다. 대상 저장소의 테스트만 한 번 실행한다.
iiSDKBuilder 자체의 테스트에는 현재 프로젝트에 있는 정적 Python 컴파일러의
절대 경로를 명시적으로 전달한다. 호출자가 이미 컴파일러 경로를 지정한 경우에는
그 값을 유지한다.

## Qt 6.8.3과 Apple 전용 대상

이 버전의 워크플로는 Qt 6.8.3과 Apple 전용 프레임워크를 설치하지 않는다. 샘플에서 `/Volumes/Storage/Qt/6.8.3`은 `find_package` 경로가 아니라 macOS 작업 트리 기록에 남아 있다. Windows 문서의 `C:/Qt/6.8.3/msvc2022_64`도 이 러너에는 없다. `Qt6_DIR`을 그 경로로 넘기지 않는다.

Qt를 요구하는 대상은 그 저장소의 옵션으로 끈다. iiFileProvider는 `-DIIFILEPROVIDER_BUILD_QT_API=OFF`이다. 시스템 SQLite가 없는 러너에서는 `-DIIFILEPROVIDER_USE_BUNDLED_SQLITE=ON`으로 저장소에 고정된 SQLite 소스를 컴파일한다.

AppKit, Metal, UIKit, Foundation, ImageIO, QuickLookThumbnailing 링크는 iiGUI와 iiFileProvider Native에서 `APPLE` 또는 iOS 조건 안에 있다. 이 두 러너의 호스트 구성은 그 소스를 컴파일하지 않는다. Apple 툴체인 파일을 넘기거나 iOS 키트를 켜지 않는다.

## 이 저장소의 푸시

입력을 비운 채 이 저장소를 구성하면 워크플로가 다음을 적용한다.

- iiSDKCore `master`를 테스트 없이 설치하고, 소스를 `-DIISDKBUILDER_CORE_SOURCE_DIR=@dep:iiSDKCore@`로 넘긴다.
- iiFileProvider `master`는 Qt API와 도구와 테스트를 끄고, 번들 SQLite로 Native를 설치한다.
- Ubuntu에는 `clang`과 `clang-tools`를, Windows에는 `llvm`을 더한다. HLS 구성이 `clang++`을 찾기 때문이다.

호출자가 `dependencies` 또는 `cmake_args`를 직접 넘기면 그 값이 위 기본값을 대체한다. apt와 Chocolatey 추가 패키지는 iiSDKBuilder를 빌드할 때 위 컴파일러 패키지에 더해진다.

---
수정: Codex (GPT-6) · 2026-12-09 22:04 KST · 호스팅 빌드 격리와 문서 색인 정리

## 작성·변경 기록

- 변경: Codex | 2026-12-09T22:04:28+09:00 | 호스팅 빌드 격리와 문서 색인 정리

수정: Codex (GPT-6) · 2026-12-09 22:56 KST · 격리된 정적 Python 컴파일러 경로 기록

- 변경: Codex | 2026-12-09T22:56:00+09:00 | 격리된 정적 Python 컴파일러 경로 기록.
