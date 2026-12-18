#pragma once
// ==========================================================================
// NodeCanvasModel.h — Logic / Video 共用的节点图剪贴板与创建生命周期
// --------------------------------------------------------------------------
// 各图只负责把 YAML 节点规格变成自己的节点；粘贴位置、ID 重映射、顶层
// 节点/连线遍历由这里统一处理。
// ==========================================================================
#include <map>
#include <string>
#include <algorithm>
#include <yaml-cpp/yaml.h>
#include "imgui.h"
#include "NodeCanvas.h"
#include "..\core\PanelSupport.h"

namespace nodecanvas
{
    class INodeCanvasModel
    {
    public:
        virtual ~INodeCanvasModel() = default;

        virtual bool HasNode(int id) const = 0;
        virtual void SelectAll() = 0;
        virtual void ClearSelection() = 0;
        virtual void NavigateToContent() = 0;
            virtual std::string CaptureState() const = 0;
        virtual void RestoreState(const std::string& state) = 0;
        virtual ImVec2 GetNodePosition(int id) const = 0;
        virtual void SetNodePosition(int id, ImVec2 pos) = 0;

        // oldId 用于建立旧 ID → 新 ID 映射；pos 已经是鼠标位置 + 相对偏移。
        virtual int CreateNodeFromClipboard(const YAML::Node& spec, int oldId, ImVec2 pos) = 0;
        virtual void CreateLinkFromClipboard(const YAML::Node& link,
            const std::map<int, int>& remap) = 0;
    };

    inline std::map<int, int> PasteNodes(INodeCanvasModel& model,
        const YAML::Node& root, ImVec2 mouseCanvas, bool& hasPos)
    {
        std::map<int, int> remap;
        hasPos = false;
        if (!root.IsMap() || !root["nodes"] || !root["nodes"].IsSequence())
            return remap;

        ImVec2 minPos(FLT_MAX, FLT_MAX);
        for (const auto& yn : root["nodes"])
        {
            if (!yn["x"] || !yn["y"]) continue;
            minPos.x = std::min(minPos.x, yn["x"].as<float>());
            minPos.y = std::min(minPos.y, yn["y"].as<float>());
            hasPos = true;
        }

        int oldId = 0;
        for (const auto& yn : root["nodes"])
        {
            oldId = yn["id"] ? yn["id"].as<int>() : oldId + 1;
            const ImVec2 oldPos(yn["x"] ? yn["x"].as<float>() : 0.0f,
                yn["y"] ? yn["y"].as<float>() : 0.0f);
            const ImVec2 pos = hasPos
                ? ImVec2(mouseCanvas.x + (oldPos.x - minPos.x),
                    mouseCanvas.y + (oldPos.y - minPos.y))
                : mouseCanvas;
            const int newId = model.CreateNodeFromClipboard(yn, oldId, pos);
            if (newId > 0)
                remap[oldId] = newId;
        }

        if (root["links"] && root["links"].IsSequence())
            for (const auto& yl : root["links"])
                model.CreateLinkFromClipboard(yl, remap);
        return remap;
    }

    inline std::string EncodeClipboard(const char* graph, const YAML::Node& body)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "type" << YAML::Value << "node_selection";
        out << YAML::Key << "graph" << YAML::Value << graph;
        out << YAML::Key << "version" << YAML::Value << 1;
        out << YAML::Key << "payload" << YAML::Value << body;
        out << YAML::EndMap;
        return out.c_str();
    }

    inline bool DecodeClipboard(const std::string& text, const char* graph, YAML::Node& body)
    {
        try
        {
            const YAML::Node root = YAML::Load(text);
            if (!root.IsMap())
                return false;
            const std::string type = root["type"] ? root["type"].as<std::string>() : "";
            const std::string g = root["graph"] ? root["graph"].as<std::string>() : "";
            if (type == "node_selection")
            {
                if (g != graph || !root["payload"])
                    return false;
                body = root["payload"];
                return true;
            }
            // 兼容旧剪贴板
            if ((g == "logic" && type == "logic_nodes") ||
                (g == "video" && type == "video_nodes"))
            {
                body = root;
                return true;
            }
        }
        catch (...) {}
        return false;
    }

    // 用已经取到的剪贴板文本粘贴（调用方负责 TakeClipboard，避免请求被二次消费）
    inline bool PasteFromText(INodeCanvasModel& model, Canvas& canvas,
        const char* graph, const std::string& text)
    {
        if (text.empty())
            return false;
        YAML::Node body;
        if (!DecodeClipboard(text, graph, body))
            return false;
        bool hasPos = false;
        PasteNodes(model, body, canvas.ScreenToCanvas(ImGui::GetMousePos()), hasPos);
        return true;
    }

    inline bool PasteFromRequest(INodeCanvasModel& model, Canvas& canvas,
        const char* graph, const std::string& panelPath)
    {
        filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None;
        std::string text;
        if (!filepanel::TakeClipboard(panelPath, req, text) ||
            req != filepanel::ClipboardRequest::Paste)
            return false;
        return PasteFromText(model, canvas, graph, text);
    }

    inline void HandleCommonShortcuts(INodeCanvasModel& model, bool focused, bool textInput)
    {
        if (!focused || textInput)
            return;
        ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A))
            model.SelectAll();
        if (ImGui::IsKeyPressed(ImGuiKey_F) ||
            (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_0)))
            model.NavigateToContent();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            model.ClearSelection();
    }
}
