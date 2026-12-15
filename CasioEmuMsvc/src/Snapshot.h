#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>
#include <utility>
#include <iosfwd>

namespace casioemu {
    class Emulator;
}

// --- SnapshotNode ---
// A single node in the snapshot tree.
struct SnapshotNode {
    uint32_t Id       = 0;
    uint32_t ParentId = 0;     // 0 = root level
    std::string Label;          // user description
    int64_t  Timestamp = 0;    // UTC epoch seconds
    std::vector<uint8_t> CompressedState;   // deflated peripheral state blob
    uint64_t UncompressedStateSize = 0;
    std::vector<uint8_t> PreviewPng;        // Desktop BMP or LCD v1 alpha planes

    void Write(std::ostream& os) const;
    void Read(std::istream& is);
};

// --- SnapshotManager ---
// Manages the in-memory snapshot tree and file I/O.
class SnapshotManager {
public:
    std::vector<SnapshotNode> Nodes;
    using PreviewProvider = std::function<std::vector<uint8_t>(casioemu::Emulator&)>;
    void SetPreviewProvider(PreviewProvider provider) { makePreview = std::move(provider); }

    // Save current emulator state as a child of parentId (0 = root).
    // Returns the new node's Id.
    uint32_t SaveSnapshot(
        casioemu::Emulator& emu,
        uint32_t parentId,
        const std::string& label,
        bool capturePreview = true,
        std::vector<uint8_t> preview = {});

    // Restore the emulator to the state stored in node with given Id.
    void LoadSnapshot(casioemu::Emulator& emu, uint32_t id);

    // Export a single node to a .snapshot file.
    void ExportNode(const std::filesystem::path& path, uint32_t id) const;

    // Export this SnapshotManager's entire tree to a .snapshot file.
    void ExportAll(const std::filesystem::path& path) const;

    // Export a subtree rooted at nodeId (inclusive) to a .snapshot file.
    void ExportSubtree(const std::filesystem::path& path, uint32_t rootId) const;

    // Import nodes from a .snapshot file (merges into current tree).
    void Import(std::istream& input);
    void Export(std::ostream& output, uint32_t rootId, bool descendants) const;
    void ImportFromFile(const std::filesystem::path& path);

    // Delete a node (and all its descendants) by Id.
    void DeleteNode(uint32_t id);

    // Get all child Ids of a given parentId.
    std::vector<uint32_t> GetChildren(uint32_t parentId) const;

    // Bind this manager to a persistent .snapshot file. When enabled, mutating
    // operations save the full tree automatically.
    void SetAutoSavePath(const std::filesystem::path& path);
    const std::filesystem::path& GetAutoSavePath() const;
    bool HasAutoSavePath() const;
    void LoadAutoSaveFile();
    // Write the current tree if the destination is new or still agrees with it.
    void FlushAutoSave() const;

private:
    uint32_t m_NextId = 1;
    std::filesystem::path m_AutoSavePath;
    static constexpr uint32_t k_Magic   = 0x5041534e; // "SNAP"
    static constexpr uint32_t k_Version = 1;

    PreviewProvider makePreview;

    // Write/read a set of nodes (used for both single and batch export).
    static void WriteNodes(std::ostream& os, const std::vector<SnapshotNode>& nodes);
    static std::vector<SnapshotNode> ReadNodes(std::istream& is, bool allowExternalParent);

    // Collect a subtree recursively.
    std::vector<SnapshotNode> CollectSubtree(uint32_t rootId) const;

    void ReplaceNodes(std::vector<SnapshotNode> nodes);
    void AppendNodes(std::vector<SnapshotNode> additions, uint32_t nextId);
    // Persist before publishing changes in Nodes. The views borrow existing
    // nodes or provisional additions; no state blobs need to be copied.
    void PersistCandidate(const std::vector<const SnapshotNode*>& candidate) const;
    static uint32_t NextIdAfter(const std::vector<SnapshotNode>& nodes);
};
