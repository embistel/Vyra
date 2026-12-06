"""Fills translations/app_ko.ts with the Korean UI strings.

Workflow after changing UI text:
  cmake --build build --target Vyra_lupdate   # refresh app_ko.ts from sources
  python scripts/fill_ko_translations.py       # fill / update translations
  cmake --build build                          # lrelease -> app_ko.qm
Strings missing here stay "unfinished" and fall back to English.
"""
import html
import re
import sys
from pathlib import Path

TS = Path(__file__).resolve().parent.parent / "translations" / "app_ko.ts"

KO = {
    # Actions / App
    "… and %1 more": "… 외 %1개",
    "Finished with %1 problem(s).": "%1개의 문제와 함께 완료되었습니다.",
    "Files already exist": "파일이 이미 있습니다",
    "%1 file(s) already exist in\n%2": "다음 위치에 이미 %1개의 파일이 있습니다.\n%2",
    "Replace all": "모두 덮어쓰기",
    "Keep existing": "기존 파일 유지",
    "Compressing": "압축 중",
    "Extracting": "압축 푸는 중",
    "Testing": "테스트 중",
    "No errors found.\n\n%1\n%2 files · %3 · %4 s\n%5": "오류가 없습니다.\n\n%1\n파일 %2개 · %3 · %4초\n%5",
    "Each file → .%1 next to it": "각 파일을 같은 위치에 .%1로",
    "Compress each file to <file>.gz": "각 파일을 <파일>.gz로 압축",
    "Compress each file to <file>.lz4": "각 파일을 <파일>.lz4로 압축",
    "Fast 7z / zip compression and extraction from the Explorer menu": "탐색기 메뉴에서 바로 하는 빠른 7z / zip 압축과 풀기",
    "Paths for a verb. Without a verb, archives are extracted here and anything else is compressed to .7z":
        "명령에 전달할 경로. 명령이 없으면 압축 파일은 그 자리에 풀고, 나머지는 .7z로 압축합니다",
    "Compress the paths to <name>.7z": "경로를 <이름>.7z로 압축",
    "Compress the paths to <name>.zip": "경로를 <이름>.zip으로 압축",
    "Extract next to the archive": "압축 파일 옆에 풀기",
    "Extract into a folder named after the archive": "압축 파일 이름의 폴더에 풀기",
    "Test archive integrity": "압축 파일 무결성 검사",
    "Install Windows Explorer integration": "Windows 탐색기 통합 설치",
    "Remove Windows Explorer integration": "Windows 탐색기 통합 제거",
    "Explorer integration is managed by the Vyra installer.\nTo change or remove it, use Windows Installed apps.":
        "탐색기 통합은 Vyra 설치 프로그램이 관리합니다.\n바꾸거나 제거하려면 Windows의 설치된 앱을 사용하세요.",
    # SettingsWindow
    "Right-click files or folders in Explorer to compress them, and archives to extract them. Vyra has no window of its own: a progress window appears while it works.":
        "탐색기에서 파일이나 폴더를 오른쪽 클릭해 압축하고, 압축 파일을 오른쪽 클릭해 푸세요. Vyra는 따로 창이 없고, 작업하는 동안 진행률 창만 나타납니다.",
    "Explorer menu": "탐색기 메뉴",
    "Remove": "제거",
    "No administrator rights are needed. On Windows 11 the entries are under \"Show more options\".":
        "관리자 권한이 필요 없습니다. Windows 11에서는 \"더 많은 옵션 표시\" 아래에 있습니다.",
    "Compression": "압축",
    "Zstd: small and fast (recommended)": "Zstd: 작고 빠름 (추천)",
    "LZ4: fastest, larger archives": "LZ4: 가장 빠름, 파일이 더 큼",
    ".7z method:": ".7z 방식:",
    "Automatic": "자동",
    "GPU (NVIDIA nvCOMP)": "GPU (NVIDIA nvCOMP)",
    "CPU (all cores)": "CPU (모든 코어)",
    "Engine:": "엔진:",
    "GPU: %1": "GPU: %1",
    "GPU unavailable (%1): the CPU is used.": "GPU를 사용할 수 없습니다 (%1). CPU를 사용합니다.",
    ".zip uses Deflate and opens anywhere. .7z with Zstd or LZ4 opens in NanaZip, 7-Zip-zstd, or the official 7-Zip with the lz4/zstd codec plugin.":
        ".zip은 Deflate를 쓰며 어디서나 열립니다. Zstd나 LZ4를 쓰는 .7z는 NanaZip, 7-Zip-zstd, 또는 lz4/zstd 코덱 플러그인을 넣은 공식 7-Zip에서 열립니다.",
    "Language:": "언어:",
    "Automatic (Windows)": "자동 (Windows 설정)",
    "Close": "닫기",
    "Installed by the Vyra installer, but a per-user menu from a portable copy hides it.":
        "Vyra 설치 프로그램이 설치했지만, 휴대용 Vyra가 만든 사용자별 메뉴가 그것을 가리고 있습니다.",
    "Remove the per-user menu": "사용자별 메뉴 제거",
    "Installed by the Vyra installer. Change or remove it in Windows Installed apps.":
        "Vyra 설치 프로그램이 설치했습니다. 바꾸거나 제거하려면 Windows의 설치된 앱을 사용하세요.",
    "Not installed.": "설치되지 않았습니다.",
    "Installed for the current user.": "현재 사용자용으로 설치되어 있습니다.",
    "Installed for another copy of Vyra:\n%1": "다른 위치의 Vyra로 설치되어 있습니다:\n%1",
    "Add to the Explorer menu": "탐색기 메뉴에 추가",
    "Refresh": "새로 고침",
    "Use this copy": "이 Vyra로 바꾸기",
    "Applies the next time Vyra starts.": "다음에 Vyra를 실행할 때 적용됩니다.",
    # ProgressDialog
    "Scanning files…": "파일 확인 중…",
    "Compressing…": "압축 중…",
    "Extracting…": "압축 푸는 중…",
    "Testing…": "테스트 중…",
    "Finishing…": "마무리 중…",
    "Processed:": "처리량:",
    "Speed:": "속도:",
    "Elapsed / remaining:": "경과 / 남은 시간:",
    "Ratio:": "압축률:",
    "Cancel": "취소",
    "Cancelling…": "취소하는 중…",
    "%1 files · %2": "파일 %1개 · %2",
    "%1 / %2 · %3 / %4 files": "%1 / %2 · 파일 %3 / %4개",
}


def main() -> int:
    text = TS.read_text(encoding="utf-8")
    missing = []

    def fill(match: re.Match) -> str:
        source = html.unescape(match.group(2))
        ko = KO.get(source)
        if ko is None:
            missing.append(source)
            return match.group(0)
        return f"{match.group(1)}<translation>{html.escape(ko, quote=False)}</translation>"

    pattern = re.compile(r"(<source>(.*?)</source>(?:\s*<comment>.*?</comment>)?\s*)<translation[^>]*?(?:/>|>.*?</translation>)", re.S)
    text = pattern.sub(fill, text)
    TS.write_text(text, encoding="utf-8", newline="\n")
    for m in missing:
        print("untranslated:", repr(m))
    print(f"filled {len(KO)} entries, {len(missing)} missing")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
