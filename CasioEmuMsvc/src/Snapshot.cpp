#include "Snapshot.h"
#include "Compress.h"
#include "Chipset/Chipset.hpp"
#include "Emulator.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <unordered_set>
#include <unordered_map>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <type_traits>

namespace {

// Write a uint32 little-endian to stream
static void WriteU32(std::ostream& os, uint32_t v) {
    os.write(reinterpret_cast<const char*>(&v), 4);
}
static void WriteU64(std::ostream& os, uint64_t v) {
    os.write(reinterpret_cast<const char*>(&v), 8);
}
static void WriteStr(std::ostream& os, const std::string& s) {
    uint32_t len = static_cast<uint32_t>(s.size());
    WriteU32(os, len);
    os.write(s.data(), len);
}
static void WriteBuf(std::ostream& os, const std::vector<uint8_t>& buf) {
    uint64_t sz = buf.size();
    WriteU64(os, sz);
    if (sz) os.write(reinterpret_cast<const char*>(buf.data()), sz);
}

static uint32_t ReadU32(std::istream& is) {
    uint32_t v = 0;
    is.read(reinterpret_cast<char*>(&v), 4);
    return v;
}
static uint64_t ReadU64(std::istream& is) {
    uint64_t v = 0;
    is.read(reinterpret_cast<char*>(&v), 8);
    return v;
}
static std::string ReadStr(std::istream& is) {
    uint32_t len = ReadU32(is);
    if (len > 65536) throw std::runtime_error("Snapshot string too long");
    std::string s(len, '\0');
    is.read(s.data(), len);
    return s;
}
static std::vector<uint8_t> ReadBuf(std::istream& is) {
    uint64_t sz = ReadU64(is);
    if (sz > 256ULL * 1024 * 1024) throw std::runtime_error("Snapshot buffer too large");
    std::vector<uint8_t> buf(sz);
    if (sz) is.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

constexpr uint64_t k_MaxPayload = 256ULL * 1024 * 1024;
constexpr size_t k_MaxNodes = 100000;
static_assert(std::is_nothrow_move_constructible_v<SnapshotNode>);

static bool RegularSnapshotExists(const std::filesystem::path& path) {
    std::error_code ec;
    const auto type = std::filesystem::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory) return false;
    if (ec) throw std::filesystem::filesystem_error("Cannot inspect snapshot file", path, ec);
    if (!std::filesystem::exists(type)) return false;
    if (!std::filesystem::is_regular_file(type))
        throw std::runtime_error("Snapshot path is not a regular file: " + path.string());
    return true;
}

// Compare the bytes of an existing autosave to the committed in-memory tree.
// Never replace a different (including truncated/corrupt) on-disk version.
// Streaming comparison avoids loading or allocating arbitrary on-disk blobs.
class SnapshotByteMatcher final : public std::streambuf {
public:
    explicit SnapshotByteMatcher(std::istream& file) : file(file) {}
private:
    std::istream& file;
    std::array<char, 64 * 1024> buffer{};
    std::streamsize xsputn(const char* data, std::streamsize size) override {
        std::streamsize matched = 0;
        while (matched < size) {
            const auto count = std::min<std::streamsize>(size - matched, buffer.size());
            file.read(buffer.data(), count);
            if (file.gcount() != count || std::memcmp(buffer.data(), data + matched, count))
                return matched;
            matched += count;
        }
        return matched;
    }
};

// Atomically replace an autosave from a private staging directory on the same
// filesystem. A failed write/close/rename cannot truncate the committed file.
// An exclusive directory also avoids reusing a stale or linked .tmp filename.
class SnapshotStaging final {
public:
    explicit SnapshotStaging(const std::filesystem::path& parent) {
        static std::atomic<uint64_t> serial{0};
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            auto dir = parent / (".casioemu-snapshot-" + std::to_string(now) + "-" +
                std::to_string(serial.fetch_add(1, std::memory_order_relaxed)));
            auto file = dir / "pending";
            if (std::filesystem::create_directory(dir)) {
                directory = std::move(dir);
                pending = std::move(file);
                return;
            }
        }
        throw std::runtime_error("Cannot create snapshot staging directory");
    }
    ~SnapshotStaging() {
        std::error_code ignored;
        std::filesystem::remove(pending, ignored);
        std::filesystem::remove(directory, ignored);
    }
    SnapshotStaging(const SnapshotStaging&) = delete;
    SnapshotStaging& operator=(const SnapshotStaging&) = delete;
    const std::filesystem::path& File() const noexcept { return pending; }
private:
    std::filesystem::path directory;
    std::filesystem::path pending;
};

static void ValidateSnapshotPayloads(const std::vector<SnapshotNode>& nodes) {
    for (const auto& node : nodes)
        Compress::Inflate(node.CompressedState.data(), node.CompressedState.size(),
                          static_cast<size_t>(node.UncompressedStateSize));
}

} // anonymous namespace

// ============================================================
// SnapshotNode serialization
// ============================================================

void SnapshotNode::Write(std::ostream& os) const {
    WriteU32(os, Id);
    WriteU32(os, ParentId);
    WriteStr(os, Label);
    os.write(reinterpret_cast<const char*>(&Timestamp), sizeof(Timestamp));
    WriteU64(os, UncompressedStateSize);
    WriteBuf(os, CompressedState);
    WriteBuf(os, PreviewPng);
}

void SnapshotNode::Read(std::istream& is) {
    Id       = ReadU32(is);
    ParentId = ReadU32(is);
    Label    = ReadStr(is);
    is.read(reinterpret_cast<char*>(&Timestamp), sizeof(Timestamp));
    UncompressedStateSize = ReadU64(is);
    CompressedState = ReadBuf(is);
    PreviewPng      = ReadBuf(is);
}

// ============================================================
// SnapshotManager helpers
// ============================================================

void SnapshotManager::WriteNodes(std::ostream& os, const std::vector<SnapshotNode>& nodes) {
    WriteU32(os, k_Magic);
    WriteU32(os, k_Version);
    WriteU64(os, static_cast<uint64_t>(nodes.size()));
    for (const auto& n : nodes)
        n.Write(os);
}

std::vector<SnapshotNode> SnapshotManager::ReadNodes(std::istream& is, bool allowExternalParent) {
    uint32_t magic   = ReadU32(is);
    uint32_t version = ReadU32(is);
    if (magic != k_Magic)
        throw std::runtime_error("Invalid snapshot file (bad magic)");
    if (version != k_Version)
        throw std::runtime_error("Unsupported snapshot version: " + std::to_string(version));
    uint64_t count = ReadU64(is);
    if (count > k_MaxNodes) throw std::runtime_error("Too many snapshot nodes");
    std::vector<SnapshotNode> nodes;
    nodes.reserve(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; ++i) {
        SnapshotNode n;
        n.Read(is);
        if (!is || !n.Id || n.Id == UINT32_MAX || n.CompressedState.empty() || !n.UncompressedStateSize || n.UncompressedStateSize > k_MaxPayload)
            throw std::runtime_error("Invalid snapshot node");
        nodes.push_back(std::move(n));
    }
    if (!is) throw std::runtime_error("Truncated snapshot");
    std::unordered_map<uint32_t,uint32_t> parents;
    for (const auto& n : nodes)
        if (!parents.emplace(n.Id,n.ParentId).second) throw std::runtime_error("Duplicate snapshot ID");
    // Older single-node and subtree files may refer to an external parent.
    std::unordered_set<uint32_t> checked;
    for (auto& n : nodes) {
        if (n.ParentId && !parents.count(n.ParentId)) {
            if (!allowExternalParent) throw std::runtime_error("Snapshot parent missing from autosave tree");
            n.ParentId = 0;
        }
        std::unordered_set<uint32_t> chain;
        for (auto id=n.Id; id && parents.count(id) && !checked.count(id); id=parents.at(id))
            if (!chain.insert(id).second) throw std::runtime_error("Cyclic snapshot tree");
        checked.insert(chain.begin(),chain.end());
    }
    return nodes;
}

uint32_t SnapshotManager::NextIdAfter(const std::vector<SnapshotNode>& nodes) {
    uint32_t nextId = 1;
    for (const auto& node : nodes) {
        nextId = std::max(nextId, node.Id + 1);
    }
    return nextId;
}

void SnapshotManager::ReplaceNodes(std::vector<SnapshotNode> nodes) {
    Nodes = std::move(nodes);
    m_NextId = NextIdAfter(Nodes);
}

void SnapshotManager::AppendNodes(std::vector<SnapshotNode> additions, uint32_t nextId) {
    std::vector<SnapshotNode> committed;
    committed.reserve(Nodes.size() + additions.size());
    if (HasAutoSavePath()) {
        std::vector<const SnapshotNode*> candidate;
        candidate.reserve(Nodes.size() + additions.size());
        for (const auto& node : Nodes) candidate.push_back(&node);
        for (const auto& node : additions) candidate.push_back(&node);
        PersistCandidate(candidate);
    }
    // Capacity is reserved and SnapshotNode is nothrow movable. Nothing below
    // can fail after the file was replaced; failed persistence never moves Nodes.
    for (auto& node : Nodes) committed.push_back(std::move(node));
    for (auto& node : additions) committed.push_back(std::move(node));
    Nodes.swap(committed);
    m_NextId = nextId;
}

// ============================================================
// Public API
// ============================================================

uint32_t SnapshotManager::SaveSnapshot(
    casioemu::Emulator& emu,
    uint32_t parentId,
    const std::string& label,
    bool capturePreview, std::vector<uint8_t> preview) {
    const std::lock_guard transaction_lock(emu.access_mx);
    if (Nodes.size() >= k_MaxNodes || m_NextId == UINT32_MAX ||
        (parentId && std::none_of(Nodes.begin(), Nodes.end(),
                                  [parentId](const auto& n) { return n.Id == parentId; })))
        throw std::invalid_argument("Invalid snapshot parent or limit");
    if (label.size() > 65536) throw std::invalid_argument("Snapshot label too long");
    // Pause emulator during the state/preview capture.
    struct PauseGuard {
        casioemu::Emulator& emu;
        bool wasPaused;
        bool active = true;
        void Resume() {
            if (active) { emu.SetPaused(wasPaused); active = false; }
        }
        ~PauseGuard() { Resume(); }
    } pause{emu, emu.GetPaused()};
    emu.SetPaused(true);

    // Serialize peripheral + CPU state
    std::ostringstream stateStream(std::ios::binary);
    emu.chipset.SaveStateAll(stateStream);
    std::string rawStr = stateStream.str();

    // Compress
    const uint8_t* rawData = reinterpret_cast<const uint8_t*>(rawStr.data());
    size_t rawSize = rawStr.size();
    if (!rawSize || rawSize > k_MaxPayload) throw std::runtime_error("Invalid snapshot payload size");
    auto compressed = Compress::Deflate(rawData, rawSize);

    // Capture screen preview
    if (capturePreview && makePreview) preview = makePreview(emu);
    if (compressed.empty() || compressed.size() > k_MaxPayload || preview.size() > k_MaxPayload)
        throw std::runtime_error("Invalid snapshot payload size");

    // Assign a provisional ID; it is consumed only after persistence succeeds.
    SnapshotNode node;
    node.Id       = m_NextId;
    node.ParentId = parentId;
    node.Label    = label;
    node.Timestamp = static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    node.UncompressedStateSize = static_cast<uint64_t>(rawSize);
    node.CompressedState = std::move(compressed);
    node.PreviewPng      = std::move(preview);

    const uint32_t newId = node.Id;
    std::vector<SnapshotNode> additions;
    additions.push_back(std::move(node));
    pause.Resume();
    AppendNodes(std::move(additions), newId + 1);
    return newId;
}

void SnapshotManager::LoadSnapshot(casioemu::Emulator& emu, uint32_t id) {
    const std::lock_guard transaction_lock(emu.access_mx);
    auto it = std::find_if(Nodes.begin(), Nodes.end(),
        [id](const SnapshotNode& n) { return n.Id == id; });
    if (it == Nodes.end())
        throw std::runtime_error("Snapshot not found: " + std::to_string(id));

    bool wasPaused = emu.GetPaused();
    emu.SetPaused(true);

    // Decompress
    auto raw = Compress::Inflate(
        it->CompressedState.data(),
        it->CompressedState.size(),
        static_cast<size_t>(it->UncompressedStateSize));

    // Deserialize
    std::istringstream is(std::string(reinterpret_cast<const char*>(raw.data()), raw.size()),
                          std::ios::binary);
    // A failed restore remains paused so the error can be inspected safely.
    emu.chipset.LoadStateAll(is);
    emu.SetPaused(wasPaused);
}

void SnapshotManager::ExportNode(const std::filesystem::path& path, uint32_t id) const {
    auto it = std::find_if(Nodes.begin(), Nodes.end(),
        [id](const SnapshotNode& n) { return n.Id == id; });
    if (it == Nodes.end())
        throw std::runtime_error("Snapshot not found: " + std::to_string(id));

    std::ofstream fs(path, std::ios::binary);
    if (!fs) throw std::runtime_error("Cannot open file for writing: " + path.string());
    WriteNodes(fs, { *it });
}

void SnapshotManager::ExportAll(const std::filesystem::path& path) const {
    std::ofstream fs(path, std::ios::binary);
    if (!fs) throw std::runtime_error("Cannot open file for writing: " + path.string());
    WriteNodes(fs, Nodes);
}

std::vector<SnapshotNode> SnapshotManager::CollectSubtree(uint32_t rootId) const {
    std::vector<SnapshotNode> result;
    std::vector<uint32_t> toVisit = { rootId };
    while (!toVisit.empty()) {
        uint32_t cur = toVisit.back(); toVisit.pop_back();
        for (const auto& n : Nodes) {
            if (n.Id == cur) result.push_back(n);
            if (n.ParentId == cur && n.Id != cur) toVisit.push_back(n.Id);
        }
    }
    return result;
}

void SnapshotManager::ExportSubtree(const std::filesystem::path& path, uint32_t rootId) const {
    auto subtree = CollectSubtree(rootId);
    std::ofstream fs(path, std::ios::binary);
    if (!fs) throw std::runtime_error("Cannot open file for writing: " + path.string());
    WriteNodes(fs, subtree);
}

void SnapshotManager::ImportFromFile(const std::filesystem::path& path) {
    std::ifstream fs(path, std::ios::binary);
    if (!fs) throw std::runtime_error("Cannot open snapshot file: " + path.string());
    Import(fs);
}

void SnapshotManager::Export(std::ostream& output, uint32_t rootId, bool descendants) const {
    if (!rootId) { WriteNodes(output, Nodes); return; }
    auto nodes = descendants ? CollectSubtree(rootId) : std::vector<SnapshotNode>{};
    if (!descendants)
        for (const auto& node : Nodes) if (node.Id == rootId) nodes.push_back(node);
    if (nodes.empty()) throw std::runtime_error("Snapshot not found");
    nodes.front().ParentId = 0;
    WriteNodes(output, nodes);
}

void SnapshotManager::Import(std::istream& input) {
    auto nodes = ReadNodes(input, true);
    if (nodes.empty() || nodes.size() + Nodes.size() > k_MaxNodes || nodes.size() > UINT32_MAX - m_NextId)
        throw std::runtime_error("Invalid snapshot count");
    // Reject damaged archives before changing the persistent tree.
    ValidateSnapshotPayloads(nodes);
    // Map against the original IDs once. New IDs may overlap old ones.
    std::unordered_map<uint32_t,uint32_t> ids;
    auto next = m_NextId;
    for (const auto& n : nodes) ids.emplace(n.Id,next++);
    for (auto& n : nodes) {
        n.Id = ids.at(n.Id);
        if (n.ParentId) n.ParentId = ids.at(n.ParentId);
    }
    AppendNodes(std::move(nodes), next);
}

void SnapshotManager::DeleteNode(uint32_t id) {
    if (std::none_of(Nodes.begin(), Nodes.end(), [id](const auto& node) { return node.Id == id; }))
        return;

    std::unordered_multimap<uint32_t, uint32_t> children;
    for (const auto& node : Nodes) children.emplace(node.ParentId, node.Id);
    std::unordered_set<uint32_t> removed;
    std::vector<uint32_t> pending{id};
    while (!pending.empty()) {
        const auto next = pending.back();
        pending.pop_back();
        if (!removed.insert(next).second) continue;
        const auto [begin, end] = children.equal_range(next);
        for (auto it = begin; it != end; ++it) pending.push_back(it->second);
    }

    std::vector<size_t> kept;
    kept.reserve(Nodes.size() - removed.size());
    for (size_t i = 0; i < Nodes.size(); ++i)
        if (!removed.count(Nodes[i].Id)) kept.push_back(i);
    std::vector<SnapshotNode> committed;
    committed.reserve(kept.size());
    if (HasAutoSavePath()) {
        std::vector<const SnapshotNode*> candidate;
        candidate.reserve(kept.size());
        for (const auto i : kept) candidate.push_back(&Nodes[i]);
        PersistCandidate(candidate);
    }
    for (const auto i : kept) committed.push_back(std::move(Nodes[i]));
    Nodes.swap(committed);
}

std::vector<uint32_t> SnapshotManager::GetChildren(uint32_t parentId) const {
    std::vector<uint32_t> result;
    for (const auto& n : Nodes)
        if (n.ParentId == parentId && n.Id != parentId)
            result.push_back(n.Id);
    return result;
}

void SnapshotManager::SetAutoSavePath(const std::filesystem::path& path) {
    m_AutoSavePath = path;
}

const std::filesystem::path& SnapshotManager::GetAutoSavePath() const {
    return m_AutoSavePath;
}

bool SnapshotManager::HasAutoSavePath() const {
    return !m_AutoSavePath.empty();
}

void SnapshotManager::LoadAutoSaveFile() {
    if (m_AutoSavePath.empty() || !RegularSnapshotExists(m_AutoSavePath)) return;

    std::ifstream fs(m_AutoSavePath, std::ios::binary);
    if (!fs) throw std::runtime_error("Cannot open snapshot file: " + m_AutoSavePath.string());
    auto nodes = ReadNodes(fs, false);
    if (fs.peek() != std::char_traits<char>::eof() || fs.bad())
        throw std::runtime_error("Invalid trailing bytes in snapshot autosave");
    ValidateSnapshotPayloads(nodes);
    ReplaceNodes(std::move(nodes));
}

void SnapshotManager::FlushAutoSave() const {
    if (!HasAutoSavePath()) return;
    std::vector<const SnapshotNode*> candidate;
    candidate.reserve(Nodes.size());
    for (const auto& node : Nodes) candidate.push_back(&node);
    PersistCandidate(candidate);
}

void SnapshotManager::PersistCandidate(const std::vector<const SnapshotNode*>& candidate) const {
    const auto parentPath = m_AutoSavePath.parent_path();
    if (!parentPath.empty()) std::filesystem::create_directories(parentPath);
    SnapshotStaging stage(parentPath);
    const auto& temp = stage.File();
    {
        std::ofstream fs;
        fs.exceptions(std::ios::failbit | std::ios::badbit);
        fs.open(temp, std::ios::binary);
        WriteU32(fs, k_Magic);
        WriteU32(fs, k_Version);
        WriteU64(fs, static_cast<uint64_t>(candidate.size()));
        for (const auto* node : candidate) node->Write(fs);
        fs.close();
    }

    // Keep the current file untouched even if it became corrupt after load.
    // Close the comparison handle before replacement (required on Windows).
    if (RegularSnapshotExists(m_AutoSavePath)) {
        std::ifstream previous(m_AutoSavePath, std::ios::binary);
        if (!previous) throw std::runtime_error("Cannot read snapshot autosave before replacement");
        SnapshotByteMatcher matcher(previous);
        std::ostream comparison(&matcher);
        WriteNodes(comparison, Nodes);
        if (!comparison || previous.peek() != std::char_traits<char>::eof() || previous.bad())
            throw std::runtime_error("Snapshot autosave changed or is corrupt; not overwritten: " + m_AutoSavePath.string());
    }
    std::filesystem::rename(temp, m_AutoSavePath);
}
