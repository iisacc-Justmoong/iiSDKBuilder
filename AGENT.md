# iiSDKBuilder 에이전트 진입점

프로젝트 작업 지침은 [AGENTS.md](AGENTS.md)와 [Workspace 지침](../../AGENTS.md)을 따른다. 관련 Markdown과 에이전트 JSON은 [문서 색인](docs/agent-index.json)에서 찾는다.

iiSDKBuilder의 패키징과 설치 이름 계약은 [동적 앱 패키징](docs/DynamicAppPackaging.md)을 따른다. 빌드 산출물은 `build/`에 두며 테스트 입력과 독립 작업 공간은 프로젝트 지침에 따라 관리한다. 앱 직접 실행과 실제 설치는 명시적으로 요청된 경우에만 수행한다.

Workspace 루트에서 `python3 -B Docs/SyncAgentDocuments.py SDK/iiSDKBuilder`로 등록된 진입 문서 투영을 동기화하고 `--check`로 재검증한다.

---
작성: Codex (OpenAI Codex) · 2026-12-12 07:58 KST

## 작성·변경 기록

- 작성: Codex | 2026-12-12T07:58:45+09:00 | 누락된 에이전트 진입 문서를 복원하고 현재 문서 동기화 경로를 연결한다.
