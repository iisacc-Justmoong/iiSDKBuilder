# 기존 프로젝트 build/ 직접 사용

iiSDKBuilder의 라이브러리 및 애플리케이션 모드는 기본적으로 키트별 격리 CMake 빌드 트리를 유지한다. `projectBuildDirectory` 또는 `--project-build-directory`를 명시하면 하나의 키트에 한해 프로젝트의 정확한 `build/`를 CMake 바이너리 디렉터리로 사용한다. 여러 키트는 캐시 충돌을 피하기 위해 거부한다. 명시하지 않은 기존 호출의 동작은 변경하지 않는다.

이 모드는 기존 CMake 캐시를 재사용하므로 이미 구성된 소스·생성기·설정이 요청과 다르면 거부한다. `BUILD_TESTING`, 설치 prefix와 지정하지 않은 다른 캐시 값을 임의의 Builder 기본값으로 덮어쓰지 않는다. 키트와 프로젝트에서 명시한 값은 사용자가 요청한 변경으로 취급한다. CMake 설치는 기존 시스템 prefix가 아니라 Builder의 별도 staging에 수행한다. 빌더 보고서와 로그는 기존 `build/` 아래에 저장되며 별도의 CMake 빌드 트리는 만들지 않는다.

애플리케이션 직접 빌드는 이미 구성된 `build/`와 그 캐시에 명시된 iiSDKCore 패키지를 사용한다. SDK 소스 합성이나 독립적인 하위 앱은 별도 CMake 트리가 필요하므로 이 모드에서 요청하면 거부한다. CMake File API의 산출물과 대상 플랫폼을 검증하고 일반 애플리케이션 모드와 같은 패키지·설치 프로그램 생성 및 정적 SDK 링크 정책을 적용한다. 지정하지 않은 패키지 경로와 프로젝트 캐시는 보존한다.
앱 타깃을 지정하지 않으면 프로젝트 이름과 같은 타깃 하나를 빌드·검증한다.
따라서 기존 캐시에서 테스트가 켜져 있어도 테스트 실행 파일을 제품에 포함하지 않는다.
이름이 다른 경우 CLI의 `--target` 또는 manifest의 `app.targets`를 명시한다.
macOS에서 동일한 Mach-O가 서명만 다른 여러 경로로 발견되면 원본을 변경하지 않는
임시 사본을 동일한 임시 서명으로 정규화하고 전체 바이트의 SHA-256을 비교한다.
정규화 후에도 다르거나 검증할 수 없으면 충돌로 실패하며, UUID 일치만으로는
동일하다고 판단하지 않는다. 검증 사본과 패키징은 트랜잭션 출력 안에서 처리한다.
실행 파일의 로드 경로를 패키지 내부로 바꾸고 재서명할 때 기존 entitlement와
서명 요구사항·실행 플래그를 보존한다. 이를 통해 앱이 요구하는 App Group 등의
권한이 패키징 단계에서 사라지지 않는다.

계획은 파일을 수정하지 않는다. 실제 빌드는 기존 `build/`와 캐시를 CMake가 갱신하므로 같은 트리에서 동시 실행하지 않아야 한다. 실행 결과의 대상 시스템은 해당 빌드 트리의 CMake 시스템 정보를 검증한다. 앱이나 다른 플랫폼의 직접 실행은 수행하지 않는다.
Apple 키트에 아키텍처나 SDK를 명시하면 기존 캐시의 값과 일치해야 한다. 명시하지
않은 아키텍처는 캐시의 대상 프로세서 또는 Apple 아키텍처에서 읽어 산출물 검사에 사용한다.

manifest에서는 `"projectBuildDirectory": true`를 사용한다. C++에서는 `Request::project_build_directory`를 지정하고, Python 클라이언트는 같은 manifest 필드를 전달한다. 기본값은 false다. 직접 빌드 중 같은 프로젝트의 다른 직접 빌드에 대해서는 `build/.iisdkbuilder-project.lock`을 사용한다. 일반 CMake 또는 다른 도구가 같은 트리를 동시에 변경하는 경우는 호출자가 직렬화해야 한다. 생성기·대상 시스템·단일 구성 생성기의 빌드 설정이 맞지 않거나 다른 소스의 캐시이면 CMake 실행 전에 거부한다.

```sh
iisdk-builder build --mode library --project /path/to/Module \
  --project-build-directory --platform host
ctest --test-dir /path/to/Module/build --output-on-failure
```

기존 캐시에 없는 새 프로젝트는 선택된 키트의 도구체인으로 `build/`를 처음 구성한다. 비어 있지 않은 디렉터리에 유효한 CMake 캐시가 없다면 임의 파일 덮어쓰기를 방지하기 위해 거부한다. `projectBuildDirectory`는 키트별 격리가 필요한 다중 플랫폼 매트릭스의 대체 기능이 아니다.
