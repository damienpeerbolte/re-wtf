#include "assets.h"

#include "mail/text.h"

#include <windows.h>

#include <wincodec.h>
#include <wincrypt.h>
#include <shlwapi.h>

#include <winrt/base.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <string_view>

namespace {
    constexpr size_t kMaxData = 6'000'000; // characters of base64
    constexpr UINT kMaxSide = 10'000;
    constexpr uint64_t kMaxPixels = 40'000'000;
    constexpr UINT kSide = 192;
    constexpr std::string_view kPhotos = "photo/";

    std::vector<uint8_t> decode(std::string_view base64) {
        DWORD size = 0;
        if (!CryptStringToBinaryA(base64.data(), DWORD(base64.size()), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr)) return {};
        std::vector<uint8_t> bytes(size);
        if (!CryptStringToBinaryA(base64.data(), DWORD(base64.size()), CRYPT_STRING_BASE64, bytes.data(), &size, nullptr, nullptr)) return {};
        bytes.resize(size);
        return bytes;
    }

    // Goes by what the data is and not by what it says it is, so that no other decoder on this computer gets to see it.
    const CLSID *decoderFor(const std::vector<uint8_t> &bytes) {
        const std::string_view start(reinterpret_cast<const char *>(bytes.data()), std::min<size_t>(bytes.size(), 8));
        if (start.starts_with("\xFF\xD8\xFF")) return &CLSID_WICJpegDecoder;
        if (start.starts_with("\x89PNG\r\n\x1A\n")) return &CLSID_WICPngDecoder;
        if (start.starts_with("GIF8")) return &CLSID_WICGifDecoder;
        return nullptr;
    }

    // The middle of the picture, as PNG.
    std::vector<uint8_t> shrink(const std::vector<uint8_t> &bytes) {
        const CLSID *kind = decoderFor(bytes);
        if (!kind) return {};
        const auto factory = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
        winrt::com_ptr<IStream> input;
        input.attach(SHCreateMemStream(bytes.data(), UINT(bytes.size())));
        if (!input) return {};
        const auto decoder = winrt::create_instance<IWICBitmapDecoder>(*kind);
        winrt::check_hresult(decoder->Initialize(input.get(), WICDecodeMetadataCacheOnDemand));
        winrt::com_ptr<IWICBitmapFrameDecode> frame;
        winrt::check_hresult(decoder->GetFrame(0, frame.put()));
        UINT width = 0, height = 0;
        winrt::check_hresult(frame->GetSize(&width, &height));
        if (width == 0 || height == 0 || width > kMaxSide || height > kMaxSide || uint64_t(width) * height > kMaxPixels) return {};

        const UINT side = std::min(width, height);
        const WICRect middle{INT((width - side) / 2), INT((height - side) / 2), INT(side), INT(side)};
        winrt::com_ptr<IWICBitmapClipper> square;
        winrt::check_hresult(factory->CreateBitmapClipper(square.put()));
        winrt::check_hresult(square->Initialize(frame.get(), &middle));
        winrt::com_ptr<IWICBitmapScaler> scaled;
        winrt::check_hresult(factory->CreateBitmapScaler(scaled.put()));
        winrt::check_hresult(scaled->Initialize(square.get(), std::min(side, kSide), std::min(side, kSide), WICBitmapInterpolationModeFant));
        winrt::com_ptr<IWICFormatConverter> pixels;
        winrt::check_hresult(factory->CreateFormatConverter(pixels.put()));
        winrt::check_hresult(pixels->Initialize(scaled.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));

        winrt::com_ptr<IStream> output;
        winrt::check_hresult(CreateStreamOnHGlobal(nullptr, TRUE, output.put()));
        winrt::com_ptr<IWICBitmapEncoder> encoder;
        winrt::check_hresult(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put()));
        winrt::check_hresult(encoder->Initialize(output.get(), WICBitmapEncoderNoCache));
        winrt::com_ptr<IWICBitmapFrameEncode> page;
        winrt::check_hresult(encoder->CreateNewFrame(page.put(), nullptr));
        winrt::check_hresult(page->Initialize(nullptr));
        winrt::check_hresult(page->WriteSource(pixels.get(), nullptr));
        winrt::check_hresult(page->Commit());
        winrt::check_hresult(encoder->Commit());

        STATSTG stat{};
        winrt::check_hresult(output->Stat(&stat, STATFLAG_NONAME));
        winrt::check_hresult(output->Seek({}, STREAM_SEEK_SET, nullptr));
        std::vector<uint8_t> result(size_t(stat.cbSize.QuadPart));
        ULONG got = 0;
        winrt::check_hresult(output->Read(result.data(), ULONG(result.size()), &got));
        result.resize(got);
        return result;
    }
}

std::filesystem::path Assets::find(const std::string &relPath) const {
    const std::filesystem::path path(text::wide(relPath));
    if (path.has_root_path() || std::ranges::count(path, std::filesystem::path(L"..")) > 0) return {};
    return root_ / path;
}

bool Assets::read(const std::string &relPath, std::vector<uint8_t> &out) const {
    if (relPath.starts_with(kPhotos)) {
        const std::lock_guard lock(mutex_);
        const auto found = photos_.find(relPath);
        if (found == photos_.end()) return false;
        out = found->second;
        return true;
    }
    const std::filesystem::path path = find(relPath);
    std::ifstream file(path, std::ios::binary);
    if (path.empty() || !file) return false;
    out.assign(std::istreambuf_iterator<char>(file), {});
    return !file.bad();
}

bool Assets::exists(const std::string &relPath) const {
    if (relPath.starts_with(kPhotos)) {
        const std::lock_guard lock(mutex_);
        return photos_.contains(relPath);
    }
    const std::filesystem::path path = find(relPath);
    std::error_code error;
    return !path.empty() && std::filesystem::is_regular_file(path, error);
}

bool Assets::list(const std::string &relDir, std::vector<std::string> &out) const {
    const std::filesystem::path dir = find(relDir);
    std::error_code error;
    if (dir.empty() || !std::filesystem::is_directory(dir, error)) return false;
    std::string prefix = relDir;
    if (!prefix.empty() && prefix.back() != '/') prefix += '/';
    for (const auto &entry: std::filesystem::directory_iterator(dir, error)) {
        if (entry.is_regular_file(error)) out.push_back(prefix + winrt::to_string(entry.path().filename().wstring()));
    }
    return true;
}

std::string Assets::addPhoto(const std::string &data) {
    const size_t comma = data.find(";base64,");
    if (!data.starts_with("data:image/") || comma == std::string::npos || data.size() > kMaxData) return "";
    const std::string path = std::string(kPhotos) + std::to_string(std::hash<std::string>{}(data)) + ".png";
    if (exists(path)) return path;
    try {
        std::vector<uint8_t> photo = shrink(decode(std::string_view(data).substr(comma + 8)));
        if (photo.empty()) return "";
        const std::lock_guard lock(mutex_);
        photos_.emplace(path, std::move(photo));
        return path;
    } catch (const winrt::hresult_error &) {
        return ""; // damaged
    }
}
