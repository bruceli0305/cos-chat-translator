#pragma once
#include <windows.h>
#include <wincrypt.h>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace chat {
std::string PlayerLinkName(std::span<const BYTE> bytes);

struct LinkInfo {
    std::string name;
    std::string details;
};

struct LocalizedLinkInfo {
    LinkInfo english;
    LinkInfo chinese;

    const LinkInfo& For(bool useChinese) const { return useChinese ? chinese : english; }
    const std::string& LabelFor(bool useChinese) const
    {
        const auto& preferred = For(useChinese).name;
        return preferred.empty() ? For(!useChinese).name : preferred;
    }
};

struct LinkPreview {
    size_t begin;
    size_t end;
    LocalizedLinkInfo info;
    std::string code;
    uint32_t pointId = 0;
    uint32_t entityId = 0;
    uint8_t kind = 0;
};

class LinkNames {
public:
    using Lookup = std::function<LocalizedLinkInfo(const std::string&, uint32_t)>;
    std::string Resolve(const std::string& source, const Lookup& lookup, std::vector<LinkPreview>& previews, bool chineseLabels = false)
    {
        std::string result;
        size_t cursor = 0, found = 0;
        while (cursor < source.size()) {
            const auto start = source.find("[&", cursor);
            const auto end = start == std::string::npos ? start : source.find(']', start + 2);
            if (end == std::string::npos || ++found > 16) { result += source.substr(cursor); break; }
            result += source.substr(cursor, start - cursor);
            const auto original = source.substr(start, end - start + 1);
            const auto encoded = source.substr(start + 2, end - start - 2);
            std::array<BYTE, 256> bytes{};
            DWORD size = static_cast<DWORD>(bytes.size());
            std::string resource;
            std::string player;
            uint32_t id = 0;
            uint32_t pointId = 0;
            uint8_t kind = 0;
            bool valid = false;
            if (!encoded.empty() && encoded.size() <= 344 && encoded.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") == std::string::npos
                && CryptStringToBinaryA(encoded.c_str(), static_cast<DWORD>(encoded.size()), CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
                    bytes.data(), &size, nullptr, nullptr) && size >= 5) {
                size_t offset = 1;
                kind = bytes[0];
                switch (kind) {
                case 1: valid = size == 5; break; // Coins
                case 2: if (size >= 6) { resource = "items"; offset = 2; } break;
                case 3: valid = true; break; // NPC text
                case 4:
                    if (size == 5 && bytes[4] == 0) {
                        pointId = bytes[1] | (uint32_t{bytes[2]} << 8) | (uint32_t{bytes[3]} << 16);
                        valid = pointId != 0;
                    }
                    break;
                case 5: valid = true; break; // PvP match
                case 6: resource = "skills"; break;
                case 7: resource = "traits"; break;
                case 8:
                    player = PlayerLinkName({bytes.data(), size});
                    valid = size >= 17;
                    break;
                case 9: valid = true; break; // Recipe
                case 10: resource = "skins"; break;
                case 11: resource = "outfits"; break;
                case 12: valid = true; break; // WvW objective
                case 13: valid = size >= 44; break; // Build template
                case 14: resource = "achievements"; break;
                case 15: case 16: valid = true; break; // Wardrobe and travel templates
                }
                if (!resource.empty()) {
                    for (size_t i = 0; i < 4; ++i) id |= uint32_t{bytes[offset + i]} << (i * 8);
                    valid = id != 0;
                }
            }
            LocalizedLinkInfo info{{player, {}}, {std::move(player), {}}};
            auto lookupId = id;
            if (pointId) {
                resource = "map-points";
                lookupId = pointId;
            } else if (kind == 12 && size == 9) {
                const auto objectiveId = uint32_t{bytes[1]} | (uint32_t{bytes[2]} << 8);
                const auto mapId = uint32_t{bytes[5]} | (uint32_t{bytes[6]} << 8);
                if (objectiveId && mapId && !bytes[3] && !bytes[4] && !bytes[7] && !bytes[8]) {
                    resource = "wvw-objectives";
                    lookupId = (mapId << 16) | objectiveId;
                }
            }
            if (lookupId) {
                const auto key = resource + "/" + std::to_string(lookupId);
                auto entry = cache_.find(key);
                if (entry == cache_.end()) {
                    if (cache_.size() >= 512) cache_.clear();
                    entry = cache_.emplace(key, lookup(resource, lookupId)).first;
                }
                info = entry->second;
            }
            const auto begin = result.size();
            const auto& label = info.LabelFor(chineseLabels);
            result += label.empty() ? original : "[" + label + "]";
            const auto entityId = kind == 13 ? uint32_t{bytes[1]} : id;
            if (valid) previews.push_back({begin, result.size(), std::move(info),
                original, pointId, entityId, kind});
            cursor = end + 1;
        }
        return result;
    }
private:
    std::map<std::string, LocalizedLinkInfo> cache_;
};
}
