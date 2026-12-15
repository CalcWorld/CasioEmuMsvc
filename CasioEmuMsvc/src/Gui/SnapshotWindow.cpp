#include "Desktop/Frontend.hpp"
#include "SnapshotWindow.h"
#include "Snapshot.h"
#include "Emulator.hpp"
#include "Chipset/Chipset.hpp"
#include "Peripheral/Screen.hpp"
#include "Ui.hpp"
#ifdef CASIOEMU_CORE_WEB
#include "WebDebuggerGui.h"
#else
#include "Ext/SysDialog.h"
#endif
#include "imgui/imgui.h"
#include <SDL.h>
#include <SDL_image.h>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include "Localization.h"

// ============================================================
// Helpers
// ============================================================

static std::string FormatTimestamp(int64_t ts) {
    time_t t = static_cast<time_t>(ts);
    struct tm tm_info;
#ifdef _WIN32
    localtime_s(&tm_info, &t);
#else
    localtime_r(&t, &tm_info);
#endif
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_info);
    return buf;
}

#ifdef CASIOEMU_CORE_WEB
static std::filesystem::path WebSnapshotExportPath(const char* fileName) {
    const auto dir = std::filesystem::path(WebDebuggerExportDir());
    std::filesystem::create_directories(dir);
    return dir / fileName;
}

static std::filesystem::path WebSnapshotImportPath() {
    const auto dir = std::filesystem::path("/tmp/imports");
    std::filesystem::create_directories(dir);
    return dir / "snapshot.snapshot";
}
#endif

static void RequestSnapshotFsSync() {
#ifdef CASIOEMU_CORE_WEB
    WebDebuggerRequestFsSync();
#endif
}

// ============================================================
// SnapshotWindow
// ============================================================

static uint32_t SaveSnapshotWithUiPreview(casioemu::Emulator& emu,uint32_t parent,const std::string& label) {
    return casioemu::WithSnapshotTree(emu,[&](SnapshotManager& tree) {
        tree.SetPreviewProvider([](casioemu::Emulator& owner) {
            if (auto* frontend=casioemu::DesktopFrontend::For(owner))
                return frontend->CaptureSnapshotPreview();
            return std::vector<uint8_t>{};
        });
        return casioemu::SaveDebugSnapshot(emu,tree,parent,label,true);
    });
}

SnapshotWindow::SnapshotWindow()
    : UIWindow("Snapshot"/*"SnapshotWindow.Title"_lc*/) { // Reminder here: don't localize ImGui window titles as they are linked to imgui presistent storage key
    inital_size = ImVec2(880, 560);
    memset(m_LabelBuf, 0, sizeof(m_LabelBuf));
}

SnapshotWindow::~SnapshotWindow() {
    m_Preview.Free();
}

void SnapshotWindow::ShowError(const std::string& msg) {
    m_ErrorMsg  = msg;
    m_ShowError = true;
}

// Native workers save alpha planes so a renderer is not required at save time.
static SDL_Surface* RenderLcdPreview(casioemu::Emulator& emu, const std::vector<uint8_t>& bytes) {
    using namespace casioemu;
    auto* screen = emu.chipset.QueryInterface<IScreenFrameProvider>();
    if (!screen) return nullptr;
    const int w = emu.hardware_id == HW_ES_PLUS || emu.hardware_id == HW_FX_5800P ? 96 : screen->GetFrameWidth();
    const int h = screen->GetFrameHeight() - (emu.hardware_id == HW_EPS6009 ? 0 : 1);
    const auto count = screen->GetStatusAlphaCount();
    if (bytes.size() != 4 + size_t(w) * h + count) return nullptr;
    const auto& sprites = emu.ModelDefinition.sprites;
    auto pixel = sprites.find("rsd_pixel");
    SDL_Rect lcd{};
    if (pixel != sprites.end()) {
        lcd = casioemu::SdlRect(pixel->second.src);
        if (emu.ModelDefinition.board_path.empty()) {
            auto pitch = pixel->second.dest;
            lcd.w += (w-1)*(pitch.w ? pitch.w : lcd.w);
            lcd.h += (h-1)*(pitch.h ? pitch.h : lcd.h);
        }
    }
    auto bounds = lcd;
    for (int i=0; i<count; ++i) {
        const auto* name = screen->StatusSpriteName(i);
        if (!name || !sprites.count(name)) continue;
        SDL_Rect r = casioemu::SdlRect(sprites.at(name).dest);
        SDL_UnionRect(&bounds, &r, &bounds);
    }
    if (SDL_RectEmpty(&bounds)) return nullptr;
    auto* surface = SDL_CreateRGBSurfaceWithFormat(0,bounds.w,bounds.h,32,SDL_PIXELFORMAT_RGBA32);
    if (!surface) return nullptr;
    SDL_FillRect(surface,nullptr,SDL_MapRGB(surface->format,214,227,214));
    const auto ink = emu.ModelDefinition.ink_color;
    if (lcd.w && lcd.h) {
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const auto alpha = bytes[4+y*w+x];
            if (!alpha) continue;
            SDL_Rect r{lcd.x-bounds.x+x*lcd.w/w,lcd.y-bounds.y+y*lcd.h/h,
                (x+1)*lcd.w/w-x*lcd.w/w,(y+1)*lcd.h/h-y*lcd.h/h};
            auto blend=[&](int fg,int bg){return Uint8((fg*alpha+bg*(255-alpha))/255);};
            SDL_FillRect(surface,&r,SDL_MapRGB(surface->format,blend(ink.r,214),blend(ink.g,227),blend(ink.b,214)));
        }
    }
    if (auto* frontend=casioemu::DesktopFrontend::For(emu); frontend && frontend->interface_surface) {
        auto* face = frontend->interface_surface;
        Uint8 previous=255;
        SDL_GetSurfaceAlphaMod(face,&previous);
        for (int i=0;i<count;++i) {
            auto* name=screen->StatusSpriteName(i);
            if (!name || !sprites.count(name)) continue;
            const auto& sprite=sprites.at(name);
            SDL_Rect src=casioemu::SdlRect(sprite.src),dest=casioemu::SdlRect(sprite.dest);
            dest.x-=bounds.x;
            dest.y-=bounds.y;
            SDL_SetSurfaceAlphaMod(face,bytes[4+w*h+i]);
            SDL_BlitScaled(face,&src,surface,&dest);
        }
        SDL_SetSurfaceAlphaMod(face,previous);
    }
    return surface;
}

void SnapshotWindow::LoadPreview(uint32_t id, const std::vector<uint8_t>& bytes) {
    if (m_Preview.NodeId == id && m_Preview.Tex) return;
    m_Preview.Free();
    m_Preview.NodeId = id;
    if (bytes.empty() || !::renderer) return;

    SDL_Surface* surface = nullptr;
    if (bytes.size() >= 4 && bytes[0]=='L' && bytes[1]=='C' && bytes[2]=='D' && bytes[3]==1) {
        surface = RenderLcdPreview(*::m_emu,bytes);
    } else if (auto* rw = SDL_RWFromConstMem(bytes.data(),static_cast<int>(bytes.size()))) {
        surface = SDL_LoadBMP_RW(rw,1);
    }
    if (!surface) return;

    m_Preview.Tex    = SDL_CreateTextureFromSurface(::renderer, surface);
    m_Preview.Width  = surface->w;
    m_Preview.Height = surface->h;
    SDL_FreeSurface(surface);
}

void SnapshotWindow::TryLoadPreview(uint32_t id) {
    if (::m_emu) LoadPreview(id,casioemu::DebugSnapshotPreview(*::m_emu,id));
    else m_Preview.Free();
}

void SnapshotWindow::CheckWebImportResult() {
#ifdef CASIOEMU_CORE_WEB
    if (m_WebImportPath.empty()) return;
    int result = 0;
    if (!WebDebuggerConsumeFileResult(m_WebImportPath.string().c_str(), &result)) return;
    const auto importPath = m_WebImportPath;
    m_WebImportPath.clear();
    if (result != 0) {
        if (result != 1) ShowError("Snapshot import was not completed.");
        return;
    }
    try {
        casioemu::ImportDebugSnapshots(*::m_emu,importPath);
        RequestSnapshotFsSync();
    } catch (const std::exception& e) {
        ShowError(e.what());
    }
#endif
}

void SnapshotWindow::RefreshTree() {
    try {
        m_Nodes = ::m_emu ? casioemu::DebugSnapshotTree(*::m_emu)
                          : std::vector<casioemu::DebugSnapshotMetadata>{};
        if (m_SelectedId && std::none_of(m_Nodes.begin(),m_Nodes.end(),[&](const auto& n){return n.Id==m_SelectedId;})) {
            m_SelectedId=0;
            m_Preview.Free();
        }
    } catch (const std::exception& e) {
        if (m_ErrorMsg != e.what()) ShowError(e.what());
    }
}

// ============================================================
// Toolbar
// ============================================================

void SnapshotWindow::RenderToolbar() {
    bool hasEmu = (::m_emu != nullptr);

    // --- Save button ---
    if (!hasEmu) ImGui::BeginDisabled();
    if (ImGui::Button("SnapshotWindow.Save"_lc)) {
        try {
            std::string lbl(m_LabelBuf);
            if (lbl.empty()) lbl = std::string("SnapshotWindow.SnapshotPrefix"_lc) + std::to_string(m_Nodes.size() + 1);
            uint32_t newId = SaveSnapshotWithUiPreview(*::m_emu,m_SelectedId,lbl);
            RequestSnapshotFsSync();
            m_SelectedId = newId;
            TryLoadPreview(newId);
            memset(m_LabelBuf, 0, sizeof(m_LabelBuf));
        } catch (const std::exception& e) {
            ShowError(e.what());
        }
    }
    if (!hasEmu) ImGui::EndDisabled();
    ImGui::SameLine();

    // --- Load button ---
    bool hasSelected = (m_SelectedId != 0 && hasEmu);
    if (!hasSelected) ImGui::BeginDisabled();
    if (ImGui::Button("SnapshotWindow.Load"_lc)) {
        try {
            casioemu::RestoreDebugSnapshot(*::m_emu, m_SelectedId);
            m_LoadSuccessTime = ImGui::GetTime();
        } catch (const std::exception& e) {
            ShowError(e.what());
        }
    }
    if (!hasSelected) ImGui::EndDisabled();
    ImGui::SameLine();

    // --- Delete button ---
    if (!hasSelected) ImGui::BeginDisabled();
    if (ImGui::Button("SnapshotWindow.Delete"_lc)) {
        if (m_SelectedId != 0) {
            m_NodeToDelete = m_SelectedId;
            ImGui::OpenPopup("Delete Confirmation");
        }
    }
    if (!hasSelected) ImGui::EndDisabled();
    ImGui::SameLine();

    ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical);
    ImGui::SameLine();

    // --- Export selected ---
    if (!hasSelected) ImGui::BeginDisabled();
    if (ImGui::Button("SnapshotWindow.ExportNode"_lc)) {
        if (m_SelectedId != 0) {
            uint32_t exportId = m_SelectedId;
#ifdef CASIOEMU_CORE_WEB
            try {
                auto path = WebSnapshotExportPath("snapshot.snapshot");
                casioemu::ExportDebugSnapshots(*::m_emu,path,exportId);
                WebDebuggerQueueDownload(path.string().c_str(), "snapshot.snapshot");
            } catch (const std::exception& e) { ShowError(e.what()); }
#else
            SystemDialogs::SaveFileDialog("snapshot.snapshot", [this, exportId](std::filesystem::path path) {
                try { casioemu::ExportDebugSnapshots(*::m_emu,path,exportId); }
                catch (const std::exception& e) { ShowError(e.what()); }
            });
#endif
        }
    }
    if (!hasSelected) ImGui::EndDisabled();
    ImGui::SameLine();

    // --- Export subtree ---
    if (!hasSelected) ImGui::BeginDisabled();
    if (ImGui::Button("SnapshotWindow.ExportSubtree"_lc)) {
        if (m_SelectedId != 0) {
            uint32_t exportId = m_SelectedId;
#ifdef CASIOEMU_CORE_WEB
            try {
                auto path = WebSnapshotExportPath("snapshot.snapshot");
                casioemu::ExportDebugSnapshots(*::m_emu,path,exportId,true);
                WebDebuggerQueueDownload(path.string().c_str(), "snapshot.snapshot");
            } catch (const std::exception& e) { ShowError(e.what()); }
#else
            SystemDialogs::SaveFileDialog("snapshot.snapshot", [this, exportId](std::filesystem::path path) {
                try { casioemu::ExportDebugSnapshots(*::m_emu,path,exportId,true); }
                catch (const std::exception& e) { ShowError(e.what()); }
            });
#endif
        }
    }
    if (!hasSelected) ImGui::EndDisabled();
    ImGui::SameLine();

    // --- Export all ---
    if (ImGui::Button("SnapshotWindow.ExportAll"_lc)) {
#ifdef CASIOEMU_CORE_WEB
        try {
            auto path = WebSnapshotExportPath("snapshots.snapshot");
            casioemu::ExportDebugSnapshots(*::m_emu,path);
            WebDebuggerQueueDownload(path.string().c_str(), "snapshots.snapshot");
        } catch (const std::exception& e) { ShowError(e.what()); }
#else
        SystemDialogs::SaveFileDialog("snapshots.snapshot", [this](std::filesystem::path path) {
            try { casioemu::ExportDebugSnapshots(*::m_emu,path); }
            catch (const std::exception& e) { ShowError(e.what()); }
        });
#endif
    }
    ImGui::SameLine();

    // --- Import ---
    if (ImGui::Button("SnapshotWindow.Import"_lc)) {
#ifdef CASIOEMU_CORE_WEB
        m_WebImportPath = WebSnapshotImportPath();
        WebDebuggerQueueOpenFile(m_WebImportPath.string().c_str(), "snapshot.snapshot");
#else
        SystemDialogs::OpenFileDialog([this](std::filesystem::path path) {
            try { casioemu::ImportDebugSnapshots(*::m_emu,path); }
            catch (const std::exception& e) { ShowError(e.what()); }
            RequestSnapshotFsSync();
        });
#endif
    }

    ImGui::Separator();

    // --- Label input ---
    ImGui::SetNextItemWidth(320);
    ImGui::InputText("SnapshotWindow.Label"_lc, m_LabelBuf, sizeof(m_LabelBuf));
    ImGui::SameLine();
    ImGui::TextDisabled("%s", "SnapshotWindow.LabelHint"_lc);
    ImGui::Separator();
}

// ============================================================
// Tree
// ============================================================

void SnapshotWindow::RenderTreeNode(uint32_t parentId, int depth) {
    for (const auto& node : m_Nodes) {
        if (node.ParentId != parentId) continue;

        bool isRoot = (node.ParentId == 0);
        bool hasChildren = false;
        for (const auto& c : m_Nodes)
            if (c.ParentId == node.Id && c.Id != node.Id) { hasChildren = true; break; }

        std::string displayLabel = node.Label.empty()
            ? (std::string("SnapshotWindow.NodePrefix"_lc) + std::to_string(node.Id))
            : node.Label;
        displayLabel += "  [" + FormatTimestamp(node.Timestamp) + "]";

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_OpenOnArrow;
        if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf;
        if (node.Id == m_SelectedId) flags |= ImGuiTreeNodeFlags_Selected;

        bool open = ImGui::TreeNodeEx(
            reinterpret_cast<void*>(static_cast<intptr_t>(node.Id)),
            flags, "%s", displayLabel.c_str());

        if (ImGui::IsItemClicked()) {
            m_SelectedId = node.Id;
            TryLoadPreview(node.Id);
        }

        // Right-click context menu
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("SnapshotWindow.SaveChild"_lc)) {
                if (::m_emu) {
                    try {
                        std::string lbl(m_LabelBuf);
                        if (lbl.empty()) lbl = std::string("SnapshotWindow.ChildOf"_lc) + std::to_string(node.Id);
                        uint32_t newId = SaveSnapshotWithUiPreview(*::m_emu,node.Id,lbl);
                        RequestSnapshotFsSync();
                        m_SelectedId = newId;
                        TryLoadPreview(newId);
                        memset(m_LabelBuf, 0, sizeof(m_LabelBuf));
                    } catch (const std::exception& e) { ShowError(e.what()); }
                }
            }
            if (ImGui::MenuItem("SnapshotWindow.LoadThis"_lc)) {
                if (::m_emu) {
                    try { casioemu::RestoreDebugSnapshot(*::m_emu, node.Id); }
                    catch (const std::exception& e) { ShowError(e.what()); }
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem("SnapshotWindow.DeleteWithChildren"_lc)) {
                m_NodeToDelete = node.Id;
                ImGui::OpenPopup("Delete Confirmation");
            }
            ImGui::EndPopup();
        }

        if (open) {
            RenderTreeNode(node.Id, depth + 1);
            ImGui::TreePop();
        }
    }
}

void SnapshotWindow::RenderTree() {
    float width = ImGui::GetContentRegionAvail().x * 0.35f;
    if (width < 250.0f) width = 250.0f; // min width
    ImGui::BeginChild("##snap_tree", ImVec2(width, 0), true);
    if (m_Nodes.empty()) {
        ImGui::TextDisabled("%s", "SnapshotWindow.NoSnapshots"_lc);
    } else {
        RenderTreeNode(0, 0);
    }
    ImGui::EndChild();
}

// ============================================================
// Details panel (preview + info)
// ============================================================

void SnapshotWindow::RenderDetails() {
    ImGui::BeginChild("##snap_detail", ImVec2(0, 0), false);

    // Find selected node
    const casioemu::DebugSnapshotMetadata* sel = nullptr;
    for (const auto& n : m_Nodes)
        if (n.Id == m_SelectedId) { sel = &n; break; }

    if (!sel) {
        ImGui::TextDisabled("%s", "SnapshotWindow.SelectToSeeDetails"_lc);
        ImGui::EndChild();
        return;
    }

    // Preview image
    if (m_Preview.Tex && m_Preview.NodeId == m_SelectedId) {
        float avail = ImGui::GetContentRegionAvail().x;
        float imgW  = static_cast<float>(m_Preview.Width);
        float imgH  = static_cast<float>(m_Preview.Height);
        float scale = avail / imgW;
        if (scale > 1.0f) scale = 1.0f;
        ImGui::Image(reinterpret_cast<ImTextureID>(m_Preview.Tex),
                     ImVec2(imgW * scale, imgH * scale));
    } else {
        ImGui::TextDisabled("%s", "SnapshotWindow.NoPreview"_lc);
    }

    ImGui::Separator();

    ImGui::Text("SnapshotWindow.ID"_lc, sel->Id);
    ImGui::Text("SnapshotWindow.ParentID"_lc, sel->ParentId);
    ImGui::Text("SnapshotWindow.LabelFmt"_lc, sel->Label.c_str());
    ImGui::Text("SnapshotWindow.SavedFmt"_lc, FormatTimestamp(sel->Timestamp).c_str());
    ImGui::Text("SnapshotWindow.StateFmt"_lc,
                static_cast<size_t>(sel->UncompressedStateSize),
                sel->CompressedSize);
    ImGui::Text("SnapshotWindow.PreviewFmt"_lc, sel->PreviewSize);

    if (ImGui::GetTime() - m_LoadSuccessTime < 3.0) {
        ImGui::Spacing();
        ImGui::TextColored(UIHelpers::kColorSuccess, "✔ Loaded");
    }

    ImGui::EndChild();
}

// ============================================================
// Main render
// ============================================================

void SnapshotWindow::RenderCore() {
    CheckWebImportResult();
    RefreshTree();
    RenderToolbar();

    // Error popup
    if (m_ShowError) {
        ImGui::OpenPopup("SnapshotWindow.ErrorTitle"_lc);
        m_ShowError = false;
    }
    if (ImGui::BeginPopupModal("SnapshotWindow.ErrorTitle"_lc, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", m_ErrorMsg.c_str());
        if (ImGui::Button("Button.Positive"_lc, ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Delete Confirmation Popup
    if (ImGui::BeginPopupModal("Delete Confirmation", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Are you sure you want to delete this snapshot?");
        if (m_NodeToDelete != 0) {
            for (const auto& node : m_Nodes) {
                if (node.Id == m_NodeToDelete) {
                    ImGui::TextDisabled("Snapshot: %s", node.Label.empty() ? (std::string("Node ") + std::to_string(node.Id)).c_str() : node.Label.c_str());
                    break;
                }
            }
        }
        ImGui::Separator();
        if (ImGui::Button("Button.Positive"_lc, ImVec2(120, 0))) {
            if (m_NodeToDelete != 0) {
                try { casioemu::DeleteDebugSnapshot(*::m_emu,m_NodeToDelete); }
                catch (const std::exception& e) { ShowError(e.what()); }
                RequestSnapshotFsSync();
                if (m_SelectedId == m_NodeToDelete) {
                    m_SelectedId = 0;
                    m_Preview.Free();
                }
                m_NodeToDelete = 0;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Button.Negative"_lc, ImVec2(120, 0))) {
            m_NodeToDelete = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Two-panel layout: tree | details
    RenderTree();
    ImGui::SameLine();
    RenderDetails();
}

UIWindow* CreateSnapshotWindow() { return new SnapshotWindow(); }
