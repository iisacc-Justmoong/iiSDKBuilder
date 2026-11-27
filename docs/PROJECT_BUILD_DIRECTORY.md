# 기존 프로젝트 build/ 직접 사용

iiSDKBuilder의 라이브러리 모드는 기본적으로 키트별 격리 CMake 빌드 트리를 유지한다. `projectBuildDirectory` 또는 `--project-build-directory`를 명시하면 하나의 키트에 한해 프로젝트의 정확한 `build/`를 CMake 바이너리 디렉터리로 사용한다. 여러 키트나 애플리케이션 모드에서는 캐시 충돌을 피하기 위해 요청을 거부한다. 명시하지 않은 기존 호출의 동작은 변경하지 않는다.

이 모드는 기존 CMake 캐시를 재사용하므로 이미 구성된 소스·생성기·설정이 요청과 다르면 거부한다. `BUILD_TESTING`, 설치 prefix와 지정하지 않은 다른 캐시 값을 임의의 Builder 기본값으로 덮어쓰지 않는다. 키트와 프로젝트에서 명시한 값은 사용자가 요청한 변경으로 취급한다. CMake 설치는 기존 시스템 prefix가 아니라 Builder의 별도 staging에 수행한다. 빌더 보고서와 로그는 기존 `build/` 아래에 저장되며 별도의 CMake 빌드 트리는 만들지 않는다.

계획은 파일을 수정하지 않는다. 실제 빌드는 기존 `build/`와 캐시를 CMake가 갱신하므로 같은 트리에서 동시 실행하지 않아야 한다. 실행 결과의 대상 시스템은 해당 빌드 트리의 CMake 시스템 정보를 검증한다. 앱이나 다른 플랫폼의 직접 실행은 수행하지 않는다.

manifest에서는 `"projectBuildDirectory": true`를 사용한다. C++에서는 `Request::project_build_directory`를 지정하고, Python 클라이언트는 같은 manifest 필드를 전달한다. 기본값은 false다. 직접 빌드 중 같은 프로젝트의 다른 직접 빌드에 대해서는 `build/.iisdkbuilder-project.lock`을 사용한다. 일반 CMake 또는 다른 도구가 같은 트리를 동시에 변경하는 경우는 호출자가 직렬화해야 한다. 생성기·대상 시스템·단일 구성 생성기의 빌드 설정이 맞지 않거나 다른 소스의 캐시이면 CMake 실행 전에 거부한다.

```sh
iisdk-builder build --mode library --project /path/to/Module \
  --project-build-directory --platform host
ctest --test-dir /path/to/Module/build --output-on-failure
```

기존 캐시에 없는 새 프로젝트는 선택된 키트의 도구체인으로 `build/`를 처음 구성한다. 비어 있지 않은 디렉터리에 유효한 CMake 캐시가 없다면 임의 파일 덮어쓰기를 방지하기 위해 거부한다. `projectBuildDirectory`는 키트별 격리가 필요한 다중 플랫폼 매트릭스의 대체 기능이 아니다.
