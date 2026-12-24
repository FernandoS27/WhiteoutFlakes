#pragma once

// ExplorerApp — the standalone model-explorer SHELL. Owns the GLFW window, the
// Dear ImGui context, and the gfx device (via RenderService), then hosts a
// StorageExplorer panel (the reusable browser + live thumbnail grid). All the
// browsing/rendering logic lives in the library's StorageExplorer; this class is
// only the window/device/ImGui boilerplate + per-frame dispatch.

#include "backend_names.h"
#include "storage_explorer.h"

#include "renderer/render_service.h"
#include "renderer/types.h"
#include "whiteout/flakes/gfx_types.h"

#include <memory>
#include <string>

struct GLFWwindow;

namespace whiteout::flakes::tools {

class ExplorerApp {
public:
    explicit ExplorerApp(renderer::RenderService& svc) : svc_(svc) {}
    ~ExplorerApp();

    bool Open(int width, int height, const BackendChoice& choice);
    void Close();
    bool ShouldClose() const;
    void Tick(float dt);

    // Open a CASC archive root in the hosted explorer panel.
    bool OpenCasc(const std::string& root);

    GLFWwindow* Window() const {
        return window_;
    }

private:
    bool OpenDevice(const BackendTry& attempt, int width, int height);
    void InitImGui();
    void ShutdownImGui();

    static void FramebufferSizeCallback(GLFWwindow* w, int width, int height);

    renderer::RenderService& svc_;
    GLFWwindow* window_ = nullptr;
    renderer::RenderTargetId targetId_ = 0;
    bool imguiInitialised_ = false;
    int lastFbW_ = 0;
    int lastFbH_ = 0;

    std::unique_ptr<StorageExplorer> explorer_;
};

} // namespace whiteout::flakes::tools
