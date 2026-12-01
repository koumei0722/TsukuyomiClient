#include "game/MiniMapMobFaces.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

#include "game/Inflate.h"

namespace tsukuyomi::minimap {
namespace {

constexpr std::uint64_t kArchiveMagic = 0x267052a0b125277dull;
constexpr std::size_t kArchiveHeader = 16, kArchiveRow = 256, kArchiveNameBytes = 247, kArchiveOffsetAt = 248;
constexpr int kMaxImageSide = 2048;
constexpr std::size_t kMaxFileBytes = 64u * 1024u * 1024u;

constexpr MobFaceEntry kTable[] = {
#define MOB_FACE(id, width, height, ...) {id, width, height, {__VA_ARGS__}},
#include "game/MiniMapMobFaces.inc"
#undef MOB_FACE
};

std::uint32_t readLe32(const std::uint8_t* at)
{
    return static_cast<std::uint32_t>(at[0]) | (static_cast<std::uint32_t>(at[1]) << 8)
           | (static_cast<std::uint32_t>(at[2]) << 16) | (static_cast<std::uint32_t>(at[3]) << 24);
}

std::uint32_t readBe32(const std::uint8_t* at)
{
    return (static_cast<std::uint32_t>(at[0]) << 24) | (static_cast<std::uint32_t>(at[1]) << 16)
           | (static_cast<std::uint32_t>(at[2]) << 8) | static_cast<std::uint32_t>(at[3]);
}

std::uint8_t paeth(int a, int b, int c)
{
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<std::uint8_t>(a);
    return static_cast<std::uint8_t>(pb <= pc ? b : c);
}

bool decodePng(std::span<const std::uint8_t> bytes, DecodedImage& out)
{
    int width = 0, height = 0, depth = 0, type = 0, interlace = 0;
    std::span<const std::uint8_t> palette, alpha;
    std::vector<char> compressed;
    for (std::size_t at = 8; at + 12 <= bytes.size();) {
        const std::size_t length = readBe32(bytes.data() + at);
        if (length > bytes.size() - at - 12) return false;
        const std::uint8_t* const body = bytes.data() + at + 8;
        const std::string_view tag(reinterpret_cast<const char*>(bytes.data() + at + 4), 4);
        if (tag == "IHDR" && length >= 13) {
            width = static_cast<int>(readBe32(body));
            height = static_cast<int>(readBe32(body + 4));
            depth = body[8];
            type = body[9];
            interlace = body[12];
        } else if (tag == "PLTE") {
            palette = {body, length};
        } else if (tag == "tRNS") {
            alpha = {body, length};
        } else if (tag == "IDAT") {
            compressed.insert(compressed.end(), body, body + length);
        } else if (tag == "IEND") {
            break;
        }
        at += length + 12;
    }
    int channels = 0;
    switch (type) {
    case 0: case 3: channels = 1; break;
    case 2: channels = 3; break;
    case 4: channels = 2; break;
    case 6: channels = 4; break;
    default: return false;
    }
    const bool depthOk = (type == 0 || type == 3) ? (depth == 1 || depth == 2 || depth == 4 || depth == 8) : depth == 8;
    if (!depthOk || width <= 0 || height <= 0 || width > kMaxImageSide || height > kMaxImageSide || interlace > 1
        || compressed.size() < 2 || (type == 3 && palette.empty())) {
        return false;
    }
    std::vector<char> raw;
    const std::size_t rawLimit = (static_cast<std::size_t>(width) * channels + 2) * height * 2 + 1024;
    if (inflate::inflateRaw(compressed.data() + 2, compressed.size() - 2, raw, rawLimit) != nullptr) return false;

    out.width = width;
    out.height = height;
    out.rgba.assign(static_cast<std::size_t>(width) * height * 4, 0);
    const int bitsPerPixel = channels * depth;
    const int filterStep = std::max(1, bitsPerPixel / 8);
    struct Pass { int startX, startY, stepX, stepY; };
    static constexpr std::array<Pass, 7> kAdam7 = {{{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4}, {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}}};
    static constexpr Pass kWhole = {0, 0, 1, 1};
    std::size_t at = 0;
    std::vector<std::uint8_t> row, previous;
    const int passes = interlace == 1 ? 7 : 1;
    for (int passIndex = 0; passIndex < passes; ++passIndex) {
        const Pass& pass = interlace == 1 ? kAdam7[static_cast<std::size_t>(passIndex)] : kWhole;
        const int passWidth = (width - pass.startX + pass.stepX - 1) / pass.stepX;
        const int passHeight = (height - pass.startY + pass.stepY - 1) / pass.stepY;
        if (passWidth <= 0 || passHeight <= 0) continue;
        const std::size_t rowBytes = (static_cast<std::size_t>(passWidth) * bitsPerPixel + 7) / 8;
        previous.assign(rowBytes, 0);
        row.resize(rowBytes);
        for (int y = 0; y < passHeight; ++y) {
            if (at + 1 + rowBytes > raw.size()) return false;
            const int filter = static_cast<std::uint8_t>(raw[at++]);
            for (std::size_t i = 0; i < rowBytes; ++i) {
                const int left = i >= static_cast<std::size_t>(filterStep) ? row[i - filterStep] : 0;
                const int up = previous[i];
                const int corner = i >= static_cast<std::size_t>(filterStep) ? previous[i - filterStep] : 0;
                int predicted = 0;
                switch (filter) {
                case 0: break;
                case 1: predicted = left; break;
                case 2: predicted = up; break;
                case 3: predicted = (left + up) / 2; break;
                case 4: predicted = paeth(left, up, corner); break;
                default: return false;
                }
                row[i] = static_cast<std::uint8_t>(static_cast<std::uint8_t>(raw[at + i]) + predicted);
            }
            at += rowBytes;
            for (int x = 0; x < passWidth; ++x) {
                std::uint8_t* const pixel = out.rgba.data()
                    + (static_cast<std::size_t>(pass.startY + y * pass.stepY) * width + pass.startX + x * pass.stepX) * 4;
                if (type == 3 || type == 0) {
                    const int bit = x * depth;
                    const int shift = 8 - depth - (bit & 7);
                    const int value = (row[static_cast<std::size_t>(bit / 8)] >> shift) & ((1 << depth) - 1);
                    if (type == 3) {
                        const std::size_t entry = static_cast<std::size_t>(value) * 3;
                        if (entry + 2 >= palette.size()) return false;
                        std::copy_n(palette.data() + entry, 3, pixel);
                        pixel[3] = static_cast<std::size_t>(value) < alpha.size() ? alpha[static_cast<std::size_t>(value)] : 255;
                    } else {
                        pixel[0] = pixel[1] = pixel[2] = static_cast<std::uint8_t>(value * 255 / ((1 << depth) - 1));
                        pixel[3] = alpha.size() == 2 && value == (alpha[0] << 8 | alpha[1]) ? 0 : 255;
                    }
                    continue;
                }
                const std::uint8_t* const source = row.data() + static_cast<std::size_t>(x) * channels;
                if (type == 4) {
                    pixel[0] = pixel[1] = pixel[2] = source[0];
                    pixel[3] = source[1];
                } else {
                    std::copy_n(source, 3, pixel);
                    const bool transparent = type == 2 && alpha.size() == 6
                        && source[0] == (alpha[0] << 8 | alpha[1])
                        && source[1] == (alpha[2] << 8 | alpha[3])
                        && source[2] == (alpha[4] << 8 | alpha[5]);
                    pixel[3] = type == 6 ? source[3] : (transparent ? 0 : 255);
                }
            }
            previous.swap(row);
            row.resize(rowBytes);
        }
    }
    return true;
}

bool decodeTga(std::span<const std::uint8_t> bytes, DecodedImage& out)
{
    if (bytes.size() < 18 || bytes[1] != 0) return false;
    const int type = bytes[2];
    const int width = bytes[12] | (bytes[13] << 8);
    const int height = bytes[14] | (bytes[15] << 8);
    const int bits = bytes[16];
    const bool topDown = (bytes[17] & 0x20) != 0;
    if ((type != 2 && type != 3 && type != 10) || width <= 0 || height <= 0 || width > kMaxImageSide || height > kMaxImageSide) return false;
    const bool gray = type == 3;
    if ((gray && bits != 8) || (!gray && bits != 24 && bits != 32)) return false;
    const std::size_t stride = static_cast<std::size_t>(bits) / 8;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    std::size_t at = 18 + static_cast<std::size_t>(bytes[0]);

    out.width = width;
    out.height = height;
    out.rgba.assign(pixels * 4, 0);
    const auto put = [&](std::size_t index, const std::uint8_t* source) {
        const std::size_t x = index % width;
        const std::size_t y = index / width;
        std::uint8_t* const pixel = out.rgba.data() + ((topDown ? y : height - 1 - y) * width + x) * 4;
        if (gray) {
            pixel[0] = pixel[1] = pixel[2] = source[0];
            pixel[3] = 255;
        } else {
            pixel[0] = source[2];
            pixel[1] = source[1];
            pixel[2] = source[0];
            pixel[3] = stride == 4 ? source[3] : 255;
        }
    };
    for (std::size_t index = 0; index < pixels;) {
        std::size_t run = 1;
        bool repeat = false;
        if (type == 10) {
            if (at >= bytes.size()) return false;
            const std::uint8_t code = bytes[at++];
            run = (code & 0x7f) + 1u;
            repeat = (code & 0x80) != 0;
        }
        if (index + run > pixels) return false;
        for (std::size_t i = 0; i < run; ++i) {
            const std::size_t source = repeat ? at : at + i * stride;
            if (source + stride > bytes.size()) return false;
            put(index + i, bytes.data() + source);
        }
        at += (repeat ? 1 : run) * stride;
        index += run;
    }
    return true;
}

std::vector<std::uint8_t> readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const std::streamoff size = in.tellg();
    if (size <= 0 || static_cast<std::uint64_t>(size) > kMaxFileBytes) return {};
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return in ? out : std::vector<std::uint8_t>{};
}

}

bool archiveEntry(std::span<const std::uint8_t> archive, std::string_view name, std::span<const std::uint8_t>& out)
{
    if (archive.size() < kArchiveHeader || name.empty() || name.size() > kArchiveNameBytes) return false;
    std::uint64_t magic = 0;
    std::memcpy(&magic, archive.data(), sizeof(magic));
    if (magic != kArchiveMagic) return false;
    const std::size_t count = readLe32(archive.data() + 8);
    if (count > (archive.size() - kArchiveHeader) / kArchiveRow) return false;
    const std::size_t base = kArchiveHeader + count * kArchiveRow;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* const row = archive.data() + kArchiveHeader + i * kArchiveRow;
        if (row[0] != name.size() || std::memcmp(row + 1, name.data(), name.size()) != 0) continue;
        const std::size_t offset = readLe32(row + kArchiveOffsetAt);
        const std::size_t size = readLe32(row + kArchiveOffsetAt + 4);
        if (offset > archive.size() - base || size > archive.size() - base - offset) return false;
        out = archive.subspan(base + offset, size);
        return true;
    }
    return false;
}

bool decodeImage(std::span<const std::uint8_t> bytes, DecodedImage& out)
{
    static constexpr std::uint8_t kPngMark[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() >= sizeof(kPngMark) && std::memcmp(bytes.data(), kPngMark, sizeof(kPngMark)) == 0) {
        return decodePng(bytes, out);
    }
    return decodeTga(bytes, out);
}

std::string overrideFileName(std::string_view id)
{
    static constexpr std::string_view kVanilla = "minecraft:";
    if (id.starts_with(kVanilla)) id.remove_prefix(kVanilla.size());
    std::string out(id);
    for (char& c : out) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!plain) c = '_';
    }
    return out + ".png";
}

const MobFaceEntry* findMobFace(std::string_view id)
{
    const auto* const end = std::end(kTable);
    const auto* const found = std::lower_bound(std::begin(kTable), end, id,
        [](const MobFaceEntry& entry, std::string_view key) { return std::string_view(entry.id) < key; });
    return found != end && id == found->id ? found : nullptr;
}

std::vector<std::uint8_t> composeMobFace(const MobFaceEntry& entry, std::span<const DecodedImage> images, int& side)
{
    const int width = entry.width;
    const int height = entry.height;
    side = std::max(width, height);
    if (side <= 0) return {};
    const auto hex = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    const int marginX = (side - width) / 2;
    const int marginY = (side - height) / 2;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(side) * side * 4, 0);
    for (std::size_t index = 0; index < images.size() && index < kMaxMobFaceLayers; ++index) {
        const MobFaceLayer& layer = entry.layers[index];
        const DecodedImage& image = images[index];
        if (layer.map == nullptr || std::strlen(layer.map) != static_cast<std::size_t>(width) * height * 4) return {};
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const char* const code = layer.map + static_cast<std::size_t>(y * width + x) * 4;
                const int u = hex(code[0]) * 16 + hex(code[1]);
                const int v = hex(code[2]) * 16 + hex(code[3]);
                if ((u == 0xff && v == 0xff) || u >= image.width || v >= image.height) continue;
                const std::uint8_t* const source = image.rgba.data() + (static_cast<std::size_t>(v) * image.width + u) * 4;
                std::uint8_t* const target = out.data() + (static_cast<std::size_t>(y + marginY) * side + x + marginX) * 4;
                const int alpha = layer.opaque ? 255 : source[3];
                if (alpha == 255 || target[3] == 0) {
                    std::copy_n(source, 3, target);
                    target[3] = static_cast<std::uint8_t>(alpha);
                } else if (alpha > 0) {
                    for (int k = 0; k < 3; ++k) {
                        target[k] = static_cast<std::uint8_t>((source[k] * alpha + target[k] * (255 - alpha)) / 255);
                    }
                    target[3] = static_cast<std::uint8_t>(alpha + target[3] * (255 - alpha) / 255);
                }
            }
        }
    }
    return out;
}

bool loadMobFace(const std::filesystem::path& resourcePacks, const MobFaceEntry& entry, std::vector<std::uint8_t>& rgba, int& side)
{
    std::vector<DecodedImage> images;
    for (const MobFaceLayer& layer : entry.layers) {
        if (layer.archive == nullptr) break;
        const std::vector<std::uint8_t> archive = readFile(resourcePacks / std::filesystem::path(layer.archive));
        std::span<const std::uint8_t> file;
        DecodedImage image;
        if (archive.empty() || !archiveEntry(archive, layer.file, file) || !decodeImage(file, image)) return false;
        images.push_back(std::move(image));
    }
    if (images.empty()) return false;
    rgba = composeMobFace(entry, images, side);
    return !rgba.empty();
}

}
