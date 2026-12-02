/*
 * Copyright 2006 The Android Open Source Project
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/text/ports/darwin/font_manager_darwin.hpp"

#include <CoreText/CoreText.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <skity/macros.hpp>
#include <vector>

#include "src/logging.hpp"
#include "src/text/ports/darwin/types_darwin.hpp"
#include "src/utils/no_destructor.hpp"

namespace skity {

namespace {

bool find_desc_str(CTFontDescriptorRef desc, CFStringRef name,
                   std::string* value) {
  UniqueCFRef<CFStringRef> ref(
      (CFStringRef)CTFontDescriptorCopyAttribute(desc, name));
  if (!ref) {
    return false;
  }

  *value = cf_string_to_string(ref.get());
  return true;
}

const char* map_css_names(const char* name) {
  static const struct {
    const char* fFrom;  // name the caller specified
    const char* fTo;    // "canonical" name we map to
  } gPairs[] = {{"sans-serif", "Helvetica"},
                {"serif", "Times"},
                {"monospace", "Courier"}};

  if (name == nullptr) {
    return nullptr;
  }
  for (size_t i = 0; i < std::size(gPairs); i++) {
    if (strcmp(name, gPairs[i].fFrom) == 0) {
      return gPairs[i].fTo;
    }
  }
  return name;
}

std::shared_ptr<TypefaceDarwin> typeface_from_desc(CTFontDescriptorRef desc) {
  CTFontRef ct_font = CTFontCreateWithFontDescriptor(desc, 0, nullptr);

  FontStyle style;

  ct_desc_to_font_style(desc, &style);

  return TypefaceDarwin::Make(style, UniqueCTFontRef(ct_font));
}

bool has_string(CTFontRef ct_font, CFStringRef string) {
  if (ct_font == nullptr || string == nullptr) {
    return false;
  }

  CFIndex length = CFStringGetLength(string);
  if (length <= 0) {
    return false;
  }

  std::vector<UniChar> characters(length);
  std::vector<CGGlyph> glyphs(length);
  CFStringGetCharacters(string, CFRangeMake(0, length), characters.data());
  return CTFontGetGlyphsForCharacters(ct_font, characters.data(), glyphs.data(),
                                      length);
}

bool is_cjk_language(CFStringRef language) {
  if (language == nullptr) {
    return false;
  }

  UniqueCFRef<CFLocaleRef> locale(
      CFLocaleCreate(kCFAllocatorDefault, language));
  if (!locale) {
    return false;
  }

  CFTypeRef language_code =
      CFLocaleGetValue(locale.get(), kCFLocaleLanguageCode);
  if (language_code == nullptr ||
      CFGetTypeID(language_code) != CFStringGetTypeID()) {
    return false;
  }

  return CFEqual(language_code, CFSTR("zh")) ||
         CFEqual(language_code, CFSTR("ja")) ||
         CFEqual(language_code, CFSTR("ko"));
}

int32_t compute_metric(const FontStyle& a, const FontStyle& b) {
  int delta_weight = a.weight() - b.weight();
  int delta_width = a.width() - b.width();
  return delta_weight * delta_weight + delta_width * delta_width * 100 * 100 +
         (a.slant() != b.slant()) * 900 * 900;
}

UniqueCFRef<CFDataRef> cfdata_from_skdata(std::shared_ptr<Data> const& data) {
  if (!data || data->Size() == 0 || !data->RawData()) {
    return nullptr;
  }

  auto* owned_data = new std::shared_ptr<Data>(data);

  CFAllocatorContext ctx = {
      0,           // CFIndex version
      owned_data,  // void* info
      nullptr,     // const void *(*retain)(const void *info);
      [](const void* info) -> void {  // void (*release)(const void *info);
        delete static_cast<const std::shared_ptr<Data>*>(info);
      },
      nullptr,  // CFStringRef (*copyDescription)(const void *info);
      nullptr,  // void * (*allocate)(CFIndex size, CFOptionFlags hint, void
                // *info);
      nullptr,  // void*(*reallocate)(void* ptr,CFIndex newsize,CFOptionFlags
                // hint,void* info);
      [](void*, void*) -> void {  // void (*deallocate)(void *ptr, void *info);
      },
      nullptr,  // CFIndex (*preferredSize)(CFIndex size, CFOptionFlags hint,
                // void *info);
  };
  UniqueCFRef<CFAllocatorRef> alloc(
      CFAllocatorCreate(kCFAllocatorDefault, &ctx));
  if (!alloc) {
    delete owned_data;
    return nullptr;
  }
  return UniqueCFRef<CFDataRef>(CFDataCreateWithBytesNoCopy(
      kCFAllocatorDefault, static_cast<const UInt8*>(data->RawData()),
      static_cast<CFIndex>(data->Size()), alloc.get()));
}

uint32_t read_big_endian_u32(const uint8_t* bytes) {
  return (static_cast<uint32_t>(bytes[0]) << 24) |
         (static_cast<uint32_t>(bytes[1]) << 16) |
         (static_cast<uint32_t>(bytes[2]) << 8) |
         static_cast<uint32_t>(bytes[3]);
}

int font_collection_count(std::shared_ptr<Data> const& data) {
  if (data == nullptr || data->Size() < 4) {
    return 0;
  }

  auto bytes = static_cast<const uint8_t*>(data->RawData());
  if (read_big_endian_u32(bytes) != SetFourByteTag('t', 't', 'c', 'f')) {
    return 1;
  }
  if (data->Size() < 12) {
    return 0;
  }
  return static_cast<int>(read_big_endian_u32(bytes + 8));
}

CFIndex descriptor_index_for_collection_index(CFIndex descriptor_count,
                                              int collection_count,
                                              int collection_index) {
  if (descriptor_count == collection_count) {
    return collection_index;
  }

  if (collection_count > 0 && descriptor_count > collection_count &&
      descriptor_count % collection_count == 0) {
    return static_cast<CFIndex>(collection_index) *
           (descriptor_count / collection_count);
  }

  return collection_index;
}

std::shared_ptr<TypefaceDarwin> typeface_from_data_desc(
    CTFontDescriptorRef desc, int collection_index,
    std::shared_ptr<Data> source_data) {
  if (!desc) {
    return nullptr;
  }

  UniqueCTFontRef ct_font(CTFontCreateWithFontDescriptor(desc, 0, nullptr));
  if (!ct_font) {
    return nullptr;
  }

  UniqueCFRef<CTFontDescriptorRef> font_desc(
      CTFontCopyFontDescriptor(ct_font.get()));
  FontStyle style;
  ct_desc_to_font_style(font_desc ? font_desc.get() : desc, &style, true);
  return TypefaceDarwin::MakeWithoutCache(
      style, std::move(ct_font), collection_index, std::move(source_data));
}

std::shared_ptr<TypefaceDarwin> typeface_from_data(
    std::shared_ptr<Data> const& data, int ttc_index) {
  if (ttc_index < 0 || data == nullptr || data->Size() == 0) {
    return nullptr;
  }

  int collection_count = font_collection_count(data);
  if (collection_count <= 0 || ttc_index >= collection_count) {
    return nullptr;
  }

  UniqueCFRef<CFDataRef> cf_data(cfdata_from_skdata(data));
  if (!cf_data) {
    return nullptr;
  }

  UniqueCFRef<CTFontDescriptorRef> desc;
  if (ttc_index == 0) {
    desc.reset(CTFontManagerCreateFontDescriptorFromData(cf_data.get()));
    return typeface_from_data_desc(desc.get(), ttc_index, data);
  }

  UniqueCFRef<CFArrayRef> descriptors(
      CTFontManagerCreateFontDescriptorsFromData(cf_data.get()));
  if (!descriptors) {
    return nullptr;
  }
  CFIndex count = CFArrayGetCount(descriptors.get());
  CFIndex descriptor_index =
      descriptor_index_for_collection_index(count, collection_count, ttc_index);
  if (descriptor_index < 0 || descriptor_index >= count) {
    return nullptr;
  }
  auto raw_desc = static_cast<CTFontDescriptorRef>(
      CFArrayGetValueAtIndex(descriptors.get(), descriptor_index));
  if (!raw_desc) {
    return nullptr;
  }
  desc.reset(static_cast<CTFontDescriptorRef>(CFRetain(raw_desc)));

  return typeface_from_data_desc(desc.get(), ttc_index, data);
}

UniqueCFRef<CTFontDescriptorRef> create_descriptor(CFStringRef cf_family_name,
                                                   const FontStyle& style) {
  UniqueCFRef<CFMutableDictionaryRef> cf_attributes(CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks));

  UniqueCFRef<CFMutableDictionaryRef> cf_traits(CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks));

  if (!cf_attributes || !cf_traits) {
    return nullptr;
  }

  font_style_to_ct_trait(style, cf_traits.get());
  // CTFontTraits
  CFDictionaryAddValue(cf_attributes.get(), kCTFontTraitsAttribute,
                       cf_traits.get());

  // CTFontFamilyName
  if (cf_family_name) {
    CFDictionaryAddValue(cf_attributes.get(), kCTFontFamilyNameAttribute,
                         cf_family_name);
  }

  return UniqueCFRef<CTFontDescriptorRef>(
      CTFontDescriptorCreateWithAttributes(cf_attributes.get()));
}

UniqueCFRef<CTFontDescriptorRef> create_descriptor(const char* family_name,
                                                   const FontStyle& style) {
  UniqueCFRef<CFStringRef> cf_family_name;
  if (family_name) {
    cf_family_name.reset(
        CFStringCreateWithCString(nullptr, family_name, kCFStringEncodingUTF8));
  }
  return create_descriptor(cf_family_name.get(), style);
}

UniqueCFRef<CFSetRef> name_required() {
  CFStringRef set_values[] = {kCTFontFamilyNameAttribute};
  return UniqueCFRef<CFSetRef>(CFSetCreate(
      kCFAllocatorDefault, reinterpret_cast<const void**>(set_values),
      std::size(set_values), &kCFTypeSetCallBacks));
}

}  // namespace

FontStyleSetDarwin::FontStyleSetDarwin(UniqueCFRef<CTFontDescriptorRef> desc)
    : cf_desc(std::move(desc)),
      mached_desc_(CTFontDescriptorCreateMatchingFontDescriptors(cf_desc.get(),
                                                                 nullptr)),
      typefaces_(Count()) {}

int FontStyleSetDarwin::Count() {
  if (!mached_desc_) {
    return 0;
  }

  return CFArrayGetCount(mached_desc_.get());
}

void FontStyleSetDarwin::GetStyle(int index, FontStyle* style,
                                  std::string* name) {
  int32_t count = Count();
  if (index >= count) {
    return;
  }

  CTFontDescriptorRef desc =
      (CTFontDescriptorRef)CFArrayGetValueAtIndex(mached_desc_.get(), index);

  if (style) {
    ct_desc_to_font_style(desc, style);
  }

  if (name) {
    if (!find_desc_str(desc, kCTFontStyleNameAttribute, name)) {
      name->clear();
    }
  }
}

std::shared_ptr<Typeface> FontStyleSetDarwin::CreateTypeface(int index) {
  if (index >= static_cast<int32_t>(typefaces_.size())) {
    return nullptr;
  }

  if (typefaces_[index] == nullptr) {
    typefaces_[index] = typeface_from_desc(
        (CTFontDescriptorRef)CFArrayGetValueAtIndex(mached_desc_.get(), index));
  }

  return typefaces_[index];
}

std::shared_ptr<Typeface> FontStyleSetDarwin::MatchStyle(
    const FontStyle& pattern) {
  int best_metric = std::numeric_limits<int32_t>::max();

  int32_t index = -1;

  for (int i = 0; i < Count(); ++i) {
    CTFontDescriptorRef desc =
        (CTFontDescriptorRef)CFArrayGetValueAtIndex(mached_desc_.get(), i);

    FontStyle style;
    ct_desc_to_font_style(desc, &style);

    int metric = compute_metric(pattern, style);

    if (metric < best_metric) {
      best_metric = metric;
      index = i;
    }
  }

  if (index < 0) {
    return nullptr;
  }

  return CreateTypeface(index);
}

CTFontDescriptorRef FontStyleSetDarwin::GetCTFontDescriptor() const {
  return cf_desc.get();
}

FontManagerDarwin::FontManagerDarwin()
    : cf_family_names_(CTFontManagerCopyAvailableFontFamilyNames()), count_(0) {
  if (cf_family_names_) {
    count_ = static_cast<int>(CFArrayGetCount(cf_family_names_.get()));
  }
}

std::shared_ptr<FontStyleSetDarwin> FontManagerDarwin::CreateStyleSet(
    CFStringRef cf_family_name) {
  UniqueCFRef<CFMutableDictionaryRef> cf_attr(CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
      &kCFTypeDictionaryValueCallBacks));

  CFDictionaryAddValue(cf_attr.get(), kCTFontFamilyNameAttribute,
                       cf_family_name);

  UniqueCFRef<CTFontDescriptorRef> desc(
      CTFontDescriptorCreateWithAttributes(cf_attr.get()));

  return std::make_shared<FontStyleSetDarwin>(std::move(desc));
}

int FontManagerDarwin::OnCountFamilies() const { return count_; }

std::string FontManagerDarwin::OnGetFamilyName(int index) const {
  if (index < 0 || index >= count_) {
    return "";
  }

  CFStringRef cf_string =
      (CFStringRef)CFArrayGetValueAtIndex(cf_family_names_.get(), index);

  return cf_string_to_string(cf_string);
}

std::shared_ptr<FontStyleSet> FontManagerDarwin::OnCreateStyleSet(
    int index) const {
  if (index < 0 || index >= count_) {
    return nullptr;
  }
  CFStringRef cf_family_name =
      (CFStringRef)CFArrayGetValueAtIndex(cf_family_names_.get(), index);
  return CreateStyleSet(cf_family_name);
}

std::shared_ptr<FontStyleSet> FontManagerDarwin::OnMatchFamily(
    const char* family_name) const {
  if (!family_name) {
    return nullptr;
  }
  family_name = map_css_names(family_name);
  UniqueCFRef<CFStringRef> cf_family_name = UniqueCFRef<CFStringRef>(
      CFStringCreateWithCString(nullptr, family_name, kCFStringEncodingUTF8));
  return CreateStyleSet(cf_family_name.get());
}

std::shared_ptr<Typeface> FontManagerDarwin::OnMatchFamilyStyle(
    const char* family_name, const FontStyle& style) const {
  family_name = map_css_names(family_name);
  UniqueCFRef<CTFontDescriptorRef> req_desc =
      create_descriptor(family_name, style);
  if (!req_desc) {
    return nullptr;
  }
  if (!family_name) {
    return typeface_from_desc(req_desc.get());
  }
  UniqueCFRef<CTFontDescriptorRef> resolved_desc(
      CTFontDescriptorCreateMatchingFontDescriptor(req_desc.get(),
                                                   name_required().get()));
  if (!resolved_desc) {
    return nullptr;
  }
  return typeface_from_desc(resolved_desc.get());
}

std::shared_ptr<Typeface> FontManagerDarwin::OnMatchFamilyStyleCharacter(
    const char* family_name, const FontStyle& style, const char* bcp47[],
    int bcp47Count, Unichar character) const {
  UniqueCFRef<CTFontDescriptorRef> desc = create_descriptor(family_name, style);
  if (!desc) {
    return nullptr;
  }
  UniqueCFRef<CTFontRef> family_font(
      CTFontCreateWithFontDescriptor(desc.get(), 0, nullptr));
  if (!family_font) {
    return nullptr;
  }

  UniqueCFRef<CFStringRef> cf_string(CFStringCreateWithBytes(
      kCFAllocatorDefault, reinterpret_cast<const UInt8*>(&character),
      sizeof(character), kCFStringEncodingUTF32LE, false));

  if (cf_string == nullptr) {
    return nullptr;
  }

  CFRange cf_range = CFRangeMake(0, CFStringGetLength(cf_string.get()));

  UniqueCFRef<CFStringRef> cf_locale;
  UniqueCFRef<CFArrayRef> system_preferred_languages;
  CFStringRef effective_language = nullptr;

  const bool has_explicit_language = bcp47 != nullptr && bcp47Count > 0 &&
                                     bcp47[0] != nullptr && bcp47[0][0] != '\0';

  if (has_explicit_language) {
    cf_locale.reset(
        CFStringCreateWithCString(nullptr, bcp47[0], kCFStringEncodingUTF8));
    if (!cf_locale) {
      return nullptr;
    }
    effective_language = cf_locale.get();
  } else {
    // Work around app-level font registration changing CoreText's default
    // fallback order, which can otherwise select a Traditional Chinese face
    // for Chinese characters when the caller does not provide a language.
    system_preferred_languages.reset(CFLocaleCopyPreferredLanguages());
    if (system_preferred_languages &&
        CFArrayGetCount(system_preferred_languages.get()) > 0) {
      CFTypeRef first_language =
          CFArrayGetValueAtIndex(system_preferred_languages.get(), 0);
      if (first_language != nullptr &&
          CFGetTypeID(first_language) == CFStringGetTypeID() &&
          CFStringGetLength(static_cast<CFStringRef>(first_language)) > 0 &&
          is_cjk_language(static_cast<CFStringRef>(first_language))) {
        effective_language = static_cast<CFStringRef>(first_language);
      }
    }
  }

  UniqueCFRef<CTFontRef> ct_font(CTFontCreateForStringWithLanguage(
      family_font.get(), cf_string.get(), cf_range, effective_language));
  if (!ct_font || !has_string(ct_font.get(), cf_string.get())) {
    return nullptr;
  }

  UniqueCFRef<CFStringRef> fallback_family(CTFontCopyFamilyName(ct_font.get()));
  if (fallback_family && CFStringGetLength(fallback_family.get()) > 0 &&
      CFStringGetCharacterAtIndex(fallback_family.get(), 0) != '.') {
    UniqueCFRef<CTFontDescriptorRef> styled_desc =
        create_descriptor(fallback_family.get(), style);
    if (styled_desc) {
      UniqueCFRef<CTFontRef> styled_font(
          CTFontCreateWithFontDescriptor(styled_desc.get(), 0, nullptr));
      if (styled_font && has_string(styled_font.get(), cf_string.get())) {
        ct_font = std::move(styled_font);
      }
    }
  }

  return TypefaceDarwin::Make(style, std::move(ct_font));
}

std::shared_ptr<Typeface> FontManagerDarwin::OnMakeFromData(
    std::shared_ptr<Data> const& data, int ttcIndex) const {
  return typeface_from_data(data, ttcIndex);
}

std::shared_ptr<Typeface> FontManagerDarwin::OnMakeFromFile(
    const char path[], int ttcIndex) const {
  if (path == nullptr) {
    return nullptr;
  }
  return OnMakeFromData(Data::MakeFromFileMapping(path), ttcIndex);
}

std::shared_ptr<Typeface> FontManagerDarwin::OnGetDefaultTypeface(
    FontStyle const& font_style) const {
  if (default_typeface_) {
    return default_typeface_;
  }

  return OnMatchFamilyStyle("Helvetica", font_style);
}

std::shared_ptr<FontManager> FontManager::RefDefault() {
  static const NoDestructor<std::shared_ptr<FontManager>> font_manager(
      [] { return std::make_shared<FontManagerDarwin>(); }());
  return *font_manager;
}

}  // namespace skity
