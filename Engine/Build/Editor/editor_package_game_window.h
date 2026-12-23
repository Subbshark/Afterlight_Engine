// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include <memory>

namespace prism { class Widget; }

namespace AE::Editor {

class Editor;
class EditorHost;
class EditorMaterialGraphEditor;
class EditorBlueprintPanel;

[[nodiscard]] std::shared_ptr<prism::Widget> BuildProjectMainLevelSettings(Editor& editor);

/// File > Package Game. A single session tied to the current editor, never a project browser.
class EditorPackageGameWindow final {
public:
    EditorPackageGameWindow(Editor& editor, EditorHost& host);
    ~EditorPackageGameWindow();
    EditorPackageGameWindow(const EditorPackageGameWindow&) = delete;
    EditorPackageGameWindow& operator=(const EditorPackageGameWindow&) = delete;
    void Frame(const EditorMaterialGraphEditor& materials, const EditorBlueprintPanel& level);
    void Shutdown();

private:
    struct Session;
    Editor& m_editor;
    EditorHost& m_host;
    std::shared_ptr<Session> m_session;
    int m_window = 0;
};

} // namespace AE::Editor
