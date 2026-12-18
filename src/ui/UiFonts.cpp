#include "ui/UiFonts.h"

namespace tamado {
namespace {

struct FontData { const void* bytes = nullptr; DWORD size = 0; };

// Resource IDs in src/resources/Tamado.rc:
// 201..203: Golos Text (Regular, Medium, SemiBold)
// 211..213: Inter (Regular, Medium, SemiBold)
// 221..223: Onest (Regular, Medium, SemiBold)
// 231..233: IBM Plex Sans (Regular, Medium, SemiBold)
constexpr int kAllFontIds[] = {201, 202, 203, 211, 212, 213, 221, 222, 223, 231, 232, 233};
constexpr int kCapsuleFontIds[] = {202, 203, 212, 213, 222, 223, 232, 233};

FontData LoadFont(int id) {
    const HMODULE module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return {};
    return {LockResource(LoadResource(module, resource)), SizeofResource(module, resource)};
}

} // namespace

PrivateUiFonts::PrivateUiFonts() {
    for (size_t i = 0; i < handles_.size() && i < std::size(kAllFontIds); ++i) {
        const auto font = LoadFont(kAllFontIds[i]);
        DWORD count = 0;
        if (font.bytes && font.size) {
            handles_[i] = AddFontMemResourceEx(const_cast<void*>(font.bytes), font.size, nullptr, &count);
        }
    }
}

PrivateUiFonts::~PrivateUiFonts() {
    for (const auto handle : handles_) if (handle) RemoveFontMemResourceEx(handle);
}

bool UiFontCollection::Initialize(IDWriteFactory* factory, bool capsuleOnly) {
    if (collection_) return true;
    Release();
    if (!factory || FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory_)))) return false;
    if (FAILED(factory_->CreateInMemoryFontFileLoader(&loader_))) { Release(); return false; }
    if (FAILED(factory_->RegisterFontFileLoader(loader_.Get()))) {
        loader_.Reset(); Release(); return false;
    }
    Microsoft::WRL::ComPtr<IDWriteFontSetBuilder1> builder;
    if (FAILED(factory_->CreateFontSetBuilder(&builder))) { Release(); return false; }

    const int* ids = capsuleOnly ? kCapsuleFontIds : kAllFontIds;
    const size_t count = capsuleOnly ? std::size(kCapsuleFontIds) : std::size(kAllFontIds);
    for (size_t i = 0; i < count; ++i) {
        const auto data = LoadFont(ids[i]);
        Microsoft::WRL::ComPtr<IDWriteFontFile> font;
        if (!data.bytes || !data.size || FAILED(loader_->CreateInMemoryFontFileReference(
                factory_.Get(), data.bytes, data.size, nullptr, &font)) ||
                FAILED(builder->AddFontFile(font.Get()))) {
            Release();
            return false;
        }
    }
    Microsoft::WRL::ComPtr<IDWriteFontSet> set;
    if (FAILED(builder->CreateFontSet(&set)) ||
        FAILED(factory_->CreateFontCollectionFromFontSet(set.Get(), &collection_))) {
        Release(); return false;
    }
    return true;
}

void UiFontCollection::Release() {
    collection_.Reset();
    if (factory_ && loader_) factory_->UnregisterFontFileLoader(loader_.Get());
    loader_.Reset();
    factory_.Reset();
}

} // namespace tamado
