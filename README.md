# Replay Save & Stop (OBS 플러그인)

OBS 기본 "리플레이 버퍼 중단" 버튼은 버퍼에 쌓인 영상을 **저장하지 않고 버립니다.**
이 플러그인은 그 버튼을 **"리플레이 저장 후 중단"**으로 바꿉니다.

- 버퍼가 꺼져 있을 때: 원래대로 "리플레이 버퍼 시작"
- 버퍼가 켜져 있을 때: 누르면 리플레이를 파일로 저장하고, 저장이 끝난 뒤 중단
- 저장이 10분 안에 끝나지 않으면 중단하지 않고 버퍼를 유지 (영상 유실 방지)
- 단축키 "리플레이 저장 후 중단" 추가 (설정 → 단축키)

OBS 기본 "리플레이 버퍼 중단" 단축키와 트레이 메뉴는 그대로(저장 없이 중단) 동작합니다.

## 설치 (Windows)

GitHub Actions 빌드 결과물(`replay-save-stop-…-windows-x64`)을 받아 압축을 풀고,
OBS를 끈 상태에서 안의 `replay-save-stop` 폴더를 `C:\ProgramData\obs-studio\plugins\` 아래에 복사합니다.

```
C:\ProgramData\obs-studio\plugins\replay-save-stop\replay-save-stop.dll
C:\ProgramData\obs-studio\plugins\replay-save-stop\data\locale\ko-KR.ini
```

OBS 플러그인 관리자가 있는 최신 OBS의 폴더 구조입니다
([새 플러그인 위치 안내](https://obsproject.com/kb/legacy-plugin-locations)).
