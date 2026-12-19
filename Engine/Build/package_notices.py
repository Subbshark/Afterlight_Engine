# Copyright (c) 2026 Westward Studio. All Rights Reserved.
"""Stage the repository's attribution inventory and checked-in license texts."""

from pathlib import Path
import shutil

NOTICE_DIRECTORY = "AfterlightNotices"
NOTICE_FILES = (
    "THIRD_PARTY_NOTICES.md",
    "Engine/Runtime/UI/assets/fonts/THIRD_PARTY_NOTICES.md",
    "Engine/Editor/EditorCore/assets/fonts/THIRD_PARTY_NOTICES.md",
    "Engine/Runtime/Prism/assets/fonts/LICENSE-Inter.txt",
    "Engine/Runtime/Prism/assets/fonts/LICENSE-DejaVu.txt",
)


def stage_notices(repo_root: Path, package_root: Path) -> None:
    for relative in NOTICE_FILES:
        destination = package_root / NOTICE_DIRECTORY / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(repo_root / relative, destination)
