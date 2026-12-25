// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <android/api-level.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <set>
#include <skity/text/font_manager.hpp>
#include <skity/text/typeface.hpp>
#include <skity/utils/settings.hpp>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "src/logging.hpp"
#include "src/text/ports/android/ndk_font_api.hpp"
#include "src/text/ports/android_fonts_parser.hpp"
#include "src/text/ports/typeface_freetype.hpp"
#include "src/utils/no_destructor.hpp"

#define DEFAULT_FONT_NAME "sans-serif"
namespace skity {

namespace {

constexpr int kAndroid16ApiLevel = 36;

std::pair<float, float> find_interval_interpolated(
    const std::vector<std::pair<float, float>>& v, float key) {
  const int n = v.size();
  if (n == 0) return {key, key};

  if (key <= v[0].first) {
    return v[0];
  }

  if (key >= v[n - 1].first) {
    return v[n - 1];
  }

  int left = 0, right = n - 1, mid;
  while (left <= right) {
    mid = (left + right) / 2;
    if (v[mid].first < key) {
      left = mid + 1;
    } else {
      right = mid - 1;
    }
  }

  if (v[left].first == key) {
    return v[left];
  }

  int i0 = left - 1;
  int i1 = left;

  float x0 = v[i0].first;
  float y0 = v[i0].second;

  float x1 = v[i1].first;
  float y1 = v[i1].second;

  if (FloatNearlyZero(x1 - x0)) {
    return {key, y0};
  }

  float t = (key - x0) / (x1 - x0);

  float y = y0 + (y1 - y0) * t;

  return {key, y};
}

// Android 16 Khmer fonts.xml can map CSS weight 400 to an out-of-range
// variable font wght axis value. Keep XML mappings unless that incompatibility
// is detected for the Khmer family on Android 16.
class Android16KhmerXmlWeightAxisFix {
 public:
  Android16KhmerXmlWeightAxisFix(
      const FontFamily& family, const std::string& variation_url,
      const std::unordered_map<std::string, std::shared_ptr<TypefaceFreeType>>&
          base_typeface_map) {
    if (!ShouldInspectFamily(family) || variation_url.empty()) {
      return;
    }

    auto typeface_iter = base_typeface_map.find(variation_url);
    if (typeface_iter == base_typeface_map.end()) {
      return;
    }

    bool has_wght_axis = false;
    for (const auto& axis :
         typeface_iter->second->GetVariationDesignParameters()) {
      if (axis.tag == SetFourByteTag('w', 'g', 'h', 't')) {
        min_wght_ = axis.min;
        max_wght_ = axis.max;
        has_wght_axis = true;
        break;
      }
    }
    if (!has_wght_axis) {
      return;
    }

    for (const auto& font_file : family.fonts) {
      if (family.base_path + font_file.file_name != variation_url) {
        continue;
      }
      auto axis_iter = font_file.axis_tags.find("wght");
      if (axis_iter == font_file.axis_tags.end()) {
        continue;
      }
      if (axis_iter->second < min_wght_ || axis_iter->second > max_wght_) {
        enabled_ = true;
        return;
      }
    }
  }

  float ResolveAxisValue(const FontFileInfo& font_file, const std::string& tag,
                         float xml_value) const {
    if (!enabled_ || tag != "wght" || font_file.weight == 0) {
      return xml_value;
    }
    float requested_weight = static_cast<float>(font_file.weight);
    return std::max(min_wght_, std::min(requested_weight, max_wght_));
  }

 private:
  static bool ShouldInspectFamily(const FontFamily& family) {
    if (android_get_device_api_level() != kAndroid16ApiLevel) {
      return false;
    }

    return std::any_of(family.languages.begin(), family.languages.end(),
                       [](const std::string& language) {
                         return language == "km" || language == "und-Khmr" ||
                                language.rfind("km-", 0) == 0 ||
                                language.find("-Khmr") != std::string::npos;
                       });
  }

  bool enabled_ = false;
  float min_wght_ = 0.f;
  float max_wght_ = 0.f;
};

std::vector<std::string> BuildLanguagePatternAndParents(const char* pattern) {
  std::vector<std::string> lang_patterns;
  if (pattern == nullptr) {
    return lang_patterns;
  }

  std::string language_pattern(pattern);
  if (language_pattern.empty()) {
    return lang_patterns;
  }

  lang_patterns.emplace_back(language_pattern);
  while (true) {
    size_t parent_pos = language_pattern.rfind('-');
    if (parent_pos == std::string::npos) {
      break;
    }

    language_pattern.resize(parent_pos);
    lang_patterns.emplace_back(language_pattern);
  }
  return lang_patterns;
}

bool FontVariantMatchesElegantSearch(FontVariants variant, bool elegant) {
  bool variant_is_elegant = variant == FontVariants::kDefault_FontVariant ||
                            variant == FontVariants::kElegant_FontVariant;
  return variant_is_elegant == elegant;
}

class TypefaceFreeTypeAndroid : public TypefaceFreeType {
 public:
  TypefaceFreeTypeAndroid(std::string font_file,
                          const std::vector<std::string>& font_languages,
                          const FontVariants variant,
                          const FontArguments& font_args,
                          const FontStyle& font_style)
      : TypefaceFreeType(font_style),
        font_file_(std::move(font_file)),
        font_languages_(font_languages),
        variant_(variant),
        font_args_(font_args) {}
  ~TypefaceFreeTypeAndroid() override = default;

  const std::string GetFontPath() const { return font_file_; }

  const std::vector<std::string>& GetFontLanguages() const {
    return font_languages_;
  }

  FontVariants GetFontVariants() const { return variant_; }

  FontArguments GetFontArguments() const { return font_args_; }

 protected:
  FaceData OnGetFaceData() const override;

 private:
  std::string font_file_;
  std::vector<std::string> font_languages_;
  FontVariants variant_;
  FontArguments font_args_;
};

FaceData TypefaceFreeTypeAndroid::OnGetFaceData() const {
  FaceData face_data;
  face_data.data = Data::MakeFromFileMapping(font_file_.c_str());
  face_data.font_args = font_args_;
  return face_data;
}

class FontStyleSetAndroid : public FontStyleSet {
 public:
  explicit FontStyleSetAndroid(const FontFamily& family) {
    fallback_for_ = family.fallback_for;

    // scan font files
    std::unordered_map<std::string, std::shared_ptr<TypefaceFreeType>>
        base_typeface_map_;
    size_t variation_count = 0;
    std::string variation_url = "";
    for (size_t index = 0; index < family.fonts.size(); ++index) {
      const FontFileInfo& font_file = family.fonts[index];
      std::string full_path = family.base_path + font_file.file_name;
      if (base_typeface_map_.find(full_path) != base_typeface_map_.end()) {
        continue;
      }

      auto data = Data::MakeFromFileMapping(full_path.c_str());
      if (!data) {
        continue;
      }
      FontArguments font_args;
      font_args.SetCollectionIndex(font_file.index);
      std::shared_ptr<TypefaceFreeType> typeface =
          TypefaceFreeType::Make(std::move(data), font_args);
      if (!typeface) {
        continue;
      }
      if (typeface->IsVariationTypeface()) {
        variation_count++;
        variation_url = full_path;
      }
      base_typeface_map_.emplace(std::move(full_path), std::move(typeface));
    }

    // check axes
    bool has_same_axes = false;  // except for weight
    Android16KhmerXmlWeightAxisFix weight_axis_fix(family, variation_url,
                                                   base_typeface_map_);
    if (Settings::GetSettings().IsAnyWeightEnabled() && variation_count == 1 &&
        !variation_url.empty()) {
      std::array<std::vector<VariationPosition>, 2> position_lists;
      std::array<std::vector<std::pair<float, float>>, 2>
          weight_mapping_lists{};

      for (size_t index = 0; index < family.fonts.size(); ++index) {
        const FontFileInfo& font_file = family.fonts[index];
        std::string full_path = family.base_path + font_file.file_name;

        if (variation_url == full_path) {
          std::vector<VariationPosition>* positions_ptr = &position_lists[0];
          std::vector<std::pair<float, float>>* weight_mapping_ptr =
              &weight_mapping_lists[0];
          VariationPosition position;
          for (auto& axis : font_file.axis_tags) {
            if (axis.first == "ital" && axis.second == 1.f) {
              positions_ptr = &position_lists[1];
              weight_mapping_ptr = &weight_mapping_lists[1];
            }

            // Several DEBUG_CHECKs are added here to help identify uncommon or
            // non-standard font configurations.
            if (axis.first == "ital" && axis.second > 0.f &&
                axis.second < 1.f) {
              DEBUG_CHECK(false);
            }
            if (axis.first == "ital" && axis.second == 1.f &&
                font_file.style != FontFileInfo::Style::kItalic) {
              DEBUG_CHECK(false);
            }
            if (axis.first == "ital" && axis.second == 0.f &&
                font_file.style != FontFileInfo::Style::kNormal) {
              DEBUG_CHECK(false);
            }

            if (axis.first != "wght") {
              const char* chars = axis.first.c_str();
              position.AddCoordinate(
                  SetFourByteTag(chars[0], chars[1], chars[2], chars[3]),
                  weight_axis_fix.ResolveAxisValue(font_file, axis.first,
                                                   axis.second));
            } else {
              weight_mapping_ptr->emplace_back(
                  font_file.weight, weight_axis_fix.ResolveAxisValue(
                                        font_file, axis.first, axis.second));
            }
          }
          positions_ptr->emplace_back(position);
        }
      }

      std::function<bool(const std::vector<VariationPosition>&)>
          check_positions =
              [](const std::vector<VariationPosition>& positions) -> bool {
        if (positions.empty()) {
          return true;
        }
        const VariationPosition& base_pos = positions[0];
        for (auto& pos : positions) {
          if (pos != base_pos) {
            return false;
          }
        }
        return true;
      };

      if (check_positions(position_lists[0]) &&
          check_positions(position_lists[1])) {
        has_same_axes = true;
        // construct weight mapping
        std::function<void(std::vector<std::pair<float, float>>&)>
            sort_mapping = [](std::vector<std::pair<float, float>>& mapping) {
              std::sort(mapping.begin(), mapping.end(),
                        [](const std::pair<float, float>& a,
                           const std::pair<float, float>& b) {
                          if (a.first < b.first) return true;
                          if (a.first > b.first) return false;
                          // a.first == b.first → compare second
                          return a.second < b.second;
                        });
            };
        sort_mapping(weight_mapping_lists[0]);
        sort_mapping(weight_mapping_lists[1]);
        weight_mappings_ = std::move(weight_mapping_lists);
      }
    }

    // This logic depends on the device manufacturer’s configuration. If the
    // configuration does not match expectations, fall back to the old logic.
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (variation_count == 1 && has_same_axes) {
      match_any_weight_ = true;
      std::set<std::string> keys;
      for (const auto& kv : base_typeface_map_) {
        keys.insert(kv.first);
      }
      for (size_t index = 0; index < family.fonts.size(); ++index) {
        const FontFileInfo& font_file = family.fonts[index];
        std::string full_path = family.base_path + font_file.file_name;
        if (keys.find(full_path) == keys.end()) {
          continue;
        }
        keys.erase(full_path);
        std::shared_ptr<TypefaceFreeType> typeface =
            base_typeface_map_.at(full_path);
        FontStyle font_style;
        font_style = typeface->GetFontStyle();
        FontArguments font_args;
        font_args.SetCollectionIndex(font_file.index);
        bool is_variation = typeface->IsVariationTypeface();
        if (is_variation) {
          VariationPosition position;
          for (auto& axis : font_file.axis_tags) {
            const char* chars = axis.first.c_str();
            position.AddCoordinate(
                SetFourByteTag(chars[0], chars[1], chars[2], chars[3]),
                weight_axis_fix.ResolveAxisValue(font_file, axis.first,
                                                 axis.second));
          }
          font_args.SetVariationDesignPosition(position);
          variation_base_ = std::make_shared<TypefaceFreeTypeAndroid>(
              full_path, family.languages, family.variant, font_args,
              font_style);
        } else {
          auto typeface_android = std::make_shared<TypefaceFreeTypeAndroid>(
              full_path, family.languages, family.variant, font_args,
              font_style);
          typefaces_freetype_.push_back(std::move(typeface_android));
        }
      }
    } else {
      for (size_t index = 0; index < family.fonts.size(); ++index) {
        const FontFileInfo& font_file = family.fonts[index];
        std::string full_path = family.base_path + font_file.file_name;
        if (base_typeface_map_.find(full_path) == base_typeface_map_.end()) {
          continue;
        }

        FontArguments font_args;
        font_args.SetCollectionIndex(font_file.index);
        FontStyle font_style;
        bool use_xml_style = true;

        std::shared_ptr<TypefaceFreeType> typeface =
            base_typeface_map_.at(full_path);
        if (font_file.axis_tags.empty()) {
          font_style = typeface->GetFontStyle();
        } else {
          if (typeface->IsVariationTypeface()) {
            VariationPosition position;
            for (auto& axis : font_file.axis_tags) {
              const char* chars = axis.first.c_str();
              position.AddCoordinate(
                  SetFourByteTag(chars[0], chars[1], chars[2], chars[3]),
                  weight_axis_fix.ResolveAxisValue(font_file, axis.first,
                                                   axis.second));
            }
            font_args.SetVariationDesignPosition(position);
            auto variation_face = typeface->MakeVariation(font_args);
            if (!variation_face) {
              continue;
            }
            TypefaceFreeType* variation_ft_face =
                static_cast<TypefaceFreeType*>(variation_face.get());
            font_style = variation_ft_face->GetFontStyle();
            font_args = variation_ft_face->GetFaceData().font_args;
          } else {
            use_xml_style = false;
            font_style = typeface->GetFontStyle();
          }
        }

        int xml_weight =
            font_file.weight != 0 ? font_file.weight : font_style.weight();
        FontStyle::Slant xml_slant = font_style.slant();
        if (font_file.style == FontFileInfo::Style::kNormal) {
          xml_slant = FontStyle::kUpright_Slant;
        } else if (font_file.style == FontFileInfo::Style::kItalic) {
          xml_slant = FontStyle::kItalic_Slant;
        }
        FontStyle xml_font_style(xml_weight, font_style.width(), xml_slant);

        auto typeface_android = std::make_shared<TypefaceFreeTypeAndroid>(
            full_path, family.languages, family.variant, font_args,
            use_xml_style ? xml_font_style : font_style);
        typefaces_freetype_.push_back(std::move(typeface_android));
      }
    }
  }

  int Count() override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    int count = typefaces_freetype_.size();
    if (count == 0 && match_any_weight_) {
      return 1;
    }
    return count;
  }

  void GetStyle(int index, FontStyle* style, std::string* name) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (index < 0 || typefaces_freetype_.size() <= static_cast<size_t>(index)) {
      return;
    }
    if (style) {
      *style = typefaces_freetype_[index]->GetFontStyle();
    }
    if (name) {
      name->clear();
    }
  }

  std::shared_ptr<Typeface> CreateTypeface(int index) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (index < 0 || typefaces_freetype_.size() <= static_cast<size_t>(index)) {
      return nullptr;
    }
    return typefaces_freetype_[index];
  }

  std::shared_ptr<Typeface> MatchStyle(const FontStyle& pattern) override {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (match_any_weight_) {
      // check whether to match exactly
      bool has_exact_weight_slant = false;
      for (auto& typeface : typefaces_freetype_) {
        FontStyle font_style = typeface->GetFontStyle();
        if (font_style.weight() == pattern.weight() &&
            font_style.slant() == pattern.slant()) {
          has_exact_weight_slant = true;
        }
      }

      // variation from base
      if (!has_exact_weight_slant && variation_base_) {
        // We create a variant typeface and insert it into the candidate list.
        FontArguments font_args = variation_base_->GetFontArguments();
        VariationPosition position;
        float xml_weight = 0.f;
        FontStyle::Slant xml_slant = FontStyle::Slant::kUpright_Slant;
        for (auto& coord :
             font_args.GetVariationDesignPosition().GetCoordinates()) {
          if (coord.axis == SetFourByteTag('w', 'g', 'h', 't')) {
            auto* weight_mapping = &weight_mappings_[0];
            if (pattern.slant() != FontStyle::kUpright_Slant &&
                !weight_mappings_[1].empty()) {
              weight_mapping = &weight_mappings_[1];
            }
            auto pair =
                find_interval_interpolated(*weight_mapping, pattern.weight());
            xml_weight = pair.first;
            position.AddCoordinate(coord.axis, pair.second);
          } else if (coord.axis == SetFourByteTag('i', 't', 'a', 'l')) {
            float ital_pos = 0.f;
            if (pattern.slant() != FontStyle::kUpright_Slant &&
                !weight_mappings_[1].empty()) {
              xml_slant = FontStyle::kItalic_Slant;
              ital_pos = 1.f;
            }
            position.AddCoordinate(coord.axis, ital_pos);
          } else {
            position.AddCoordinate(coord.axis, coord.value);
          }
        }
        font_args.SetVariationDesignPosition(position);
        auto variation = variation_base_->MakeVariation(font_args);
        if (variation) {
          std::shared_ptr<TypefaceFreeType> variation_freetype =
              std::static_pointer_cast<TypefaceFreeType>(variation);
          FontStyle font_style = variation_freetype->GetFontStyle();
          xml_weight = xml_weight != 0 ? xml_weight : font_style.weight();
          FontStyle xml_font_style(xml_weight, font_style.width(), xml_slant);
          font_args = variation_freetype->GetFaceData().font_args;

          auto typeface_android = std::make_shared<TypefaceFreeTypeAndroid>(
              variation_base_->GetFontPath(),
              variation_base_->GetFontLanguages(),
              variation_base_->GetFontVariants(), font_args, xml_font_style);
          typefaces_freetype_.push_back(std::move(typeface_android));
        }
      }
    }

    return this->MatchStyleCSS3(pattern);
  }

 private:
  bool match_any_weight_ = false;
  std::shared_ptr<TypefaceFreeTypeAndroid> variation_base_ = nullptr;
  std::array<std::vector<std::pair<float, float>>, 2> weight_mappings_;
  std::vector<std::shared_ptr<TypefaceFreeTypeAndroid>> typefaces_freetype_;
  std::string fallback_for_;

  std::recursive_mutex mutex_;

  friend class FontManagerAndroid;
};

/** On Android a single family can have many names, but our API assumes unique
 * names. Map names to the back end so that all names for a given family refer
 * to the same (non-replicated) set of typefaces. SkTDict<> doesn't let us do
 * index-based lookup, so we write our own mapping.
 */
struct NameToFamily {
  std::string name;
  std::shared_ptr<FontStyleSetAndroid> styleSet;
};

class FontManagerAndroid : public FontManager {
 public:
  FontManagerAndroid() {
    std::unique_ptr<FontResources> font_resources =
        FontResources::MakeFromFile();
    if (font_resources && !font_resources->FontFamilies().empty()) {
      valid_ = true;
      BuildNameToFamilyMap(font_resources->FontFamilies());
      FindDefaultStyleSet();
      if (Settings::GetSettings().EnableThemeFont()) {
        FindThemeTypeface(font_resources->FontFamilies()[0]);
      }
    } else {
      valid_ = false;
    }
  }

 protected:
  int OnCountFamilies() const override { return name_to_family_map_.size(); }

  std::string OnGetFamilyName(int index) const override {
    if (index < 0 || name_to_family_map_.size() <= static_cast<size_t>(index)) {
      return "";
    }
    return name_to_family_map_[index].name;
  }

  std::shared_ptr<FontStyleSet> OnCreateStyleSet(int index) const override {
    if (index < 0 || name_to_family_map_.size() <= static_cast<size_t>(index)) {
      return nullptr;
    }
    return name_to_family_map_[index].styleSet;
  }

  std::shared_ptr<FontStyleSet> OnMatchFamily(
      const char familyName[]) const override {
    if (!familyName) {
      return nullptr;
    }
    std::string name(familyName);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return (c & 0x80) ? c : ::tolower(c); });

    for (size_t i = 0; i < name_to_family_map_.size(); ++i) {
      if (name_to_family_map_[i].name == name) {
        return name_to_family_map_[i].styleSet;
      }
    }

    for (size_t i = 0; i < fallback_name_to_family_map_.size(); ++i) {
      if (fallback_name_to_family_map_[i].name == name) {
        return fallback_name_to_family_map_[i].styleSet;
      }
    }
    return nullptr;
  }

  std::shared_ptr<Typeface> OnMatchFamilyStyle(
      const char familyName[], const FontStyle& style) const override {
    std::shared_ptr<FontStyleSet> sset(this->MatchFamily(familyName));
    return sset->MatchStyle(style);
  }

  static std::shared_ptr<Typeface> find_family_style_character(
      const std::string& family_name,
      const std::vector<NameToFamily>& fallback_map, const FontStyle& style,
      bool elegant, const std::string& lang_pattern, Unichar character) {
    auto match_language = [](const std::vector<std::string>& font_langs,
                             const std::string& pattern) -> bool {
      if (pattern.empty()) {
        return true;
      }
      return std::any_of(font_langs.begin(), font_langs.end(),
                         [&pattern](const std::string& lang) {
                           return lang.rfind(pattern.c_str(), 0) == 0;
                         });
    };
    for (size_t i = 0; i < fallback_map.size(); ++i) {
      std::shared_ptr<FontStyleSetAndroid> style_set = fallback_map[i].styleSet;
      if (style_set->fallback_for_ != family_name) {
        continue;
      }
      std::shared_ptr<Typeface> typeface = style_set->MatchStyle(style);
      std::shared_ptr<TypefaceFreeTypeAndroid> typeface_android =
          std::static_pointer_cast<TypefaceFreeTypeAndroid>(typeface);

      if (!match_language(typeface_android->GetFontLanguages(), lang_pattern)) {
        continue;
      }

      if (!FontVariantMatchesElegantSearch(typeface_android->GetFontVariants(),
                                           elegant)) {
        continue;
      }

      if (typeface->UnicharToGlyph(character) != 0) {
        return typeface;
      }
    }
    return nullptr;
  }

  std::shared_ptr<Typeface> OnMatchFamilyStyleCharacter(
      const char familyName[], const FontStyle& style, const char* bcp47[],
      int bcp47_count, Unichar character) const override {
    std::vector<std::string> family_names;
    if (familyName && strlen(familyName) > 0) {
      family_names.emplace_back(familyName);
    }
    family_names.emplace_back("");

    for (const auto& family_name : family_names) {
      for (int elegant = 2; elegant-- > 0;) {
        // Match Skia's Android fallback order: try each BCP47 tag and its
        // parents as separate passes before falling back to any language.
        if (bcp47) {
          for (int bcp47_index = bcp47_count; bcp47_index-- > 0;) {
            for (const auto& lang_pattern :
                 BuildLanguagePatternAndParents(bcp47[bcp47_index])) {
              std::shared_ptr<Typeface> matching_typeface =
                  find_family_style_character(
                      family_name, fallback_name_to_family_map_, style,
                      static_cast<bool>(elegant), lang_pattern, character);
              if (matching_typeface) {
                return std::move(matching_typeface);
              }
            }
          }
        }

        std::shared_ptr<Typeface> matching_typeface =
            find_family_style_character(
                family_name, fallback_name_to_family_map_, style,
                static_cast<bool>(elegant), std::string(), character);
        if (matching_typeface) {
          return std::move(matching_typeface);
        }
      }
    }

    return nullptr;
  }

  std::shared_ptr<Typeface> OnMakeFromData(std::shared_ptr<Data> const& data,
                                           int ttcIndex) const override {
    return TypefaceFreeType::Make(data,
                                  FontArguments().SetCollectionIndex(ttcIndex));
  }

  std::shared_ptr<Typeface> OnMakeFromFile(const char path[],
                                           int ttcIndex) const override {
    auto data = Data::MakeFromFileName(path);
    return TypefaceFreeType::Make(data,
                                  FontArguments().SetCollectionIndex(ttcIndex));
  }

  std::shared_ptr<Typeface> OnGetDefaultTypeface(
      FontStyle const& font_style) const override {
    if (theme_typeface_) {
      return theme_typeface_;
    } else if (theme_font_style_set_ && theme_font_style_set_->Count() > 0) {
      // We could do better than native if we use parameter font_style
      std::shared_ptr<Typeface> theme_typeface =
          theme_font_style_set_->MatchStyle(FontStyle());
      if (theme_typeface) {
        return theme_typeface;
      }
    }
    if (default_style_set_) {
      auto default_typeface = default_style_set_->MatchStyle(font_style);
      if (default_typeface) {
        return default_typeface;
      }
    }
    for (const auto& style_set : style_sets_) {
      if (style_set != default_style_set_) {
        auto fallback_typeface = style_set->MatchStyle(font_style);
        if (fallback_typeface) {
          return fallback_typeface;
        }
      }
    }
    return nullptr;
  }

 private:
  void BuildNameToFamilyMap(std::vector<FontFamily>& font_families) {
    size_t index = 0;
    for (FontFamily& family : font_families) {
      AddFamily(family, index++);
      for (const auto& [unused, fallbackFamily] : family.fallback_families) {
        AddFamily(*fallbackFamily, index++);
      }
    }
  }

  void AddFamily(FontFamily& family, size_t index) {
    std::vector<NameToFamily>* nameToFamily = &name_to_family_map_;
    if (family.is_fallback_font) {
      nameToFamily = &fallback_name_to_family_map_;
      if (0 == family.names.size()) {
        std::stringstream stream;
        stream << '0';
        stream << std::hex << index;
        std::string result(stream.str());
        if (result.size() > 2) {
          result.erase(0, result.size() - 2);
        }
        family.names.emplace_back(result + "##fallback");
      }
    }

    std::shared_ptr<FontStyleSetAndroid> newSet =
        std::make_shared<FontStyleSetAndroid>(family);
    if (0 == newSet->Count()) {
      return;
    }

    for (const std::string& name : family.names) {
      nameToFamily->emplace_back(NameToFamily{name, newSet});
    }
    style_sets_.emplace_back(std::move(newSet));
  }

  void FindDefaultStyleSet() {
    default_style_set_ = OnMatchFamily(DEFAULT_FONT_NAME);
    if (!default_style_set_ && !style_sets_.empty()) {
      default_style_set_ = style_sets_[0];
    }
  }

  bool FindThemeTypeface(const FontFamily& family) {
    NdkFontAPI* api_pointer = NdkFontAPI::GetNdkFontAPI();
    if (!api_pointer) {
      return false;
    }
    const NdkFontAPI& api = *api_pointer;
    SystemFontIterator fontIter(api);
    if (!fontIter) {
      return false;
    }

    size_t non_system = 0;
    SystemFont theme_font(api, nullptr);
    while (auto font = fontIter.next()) {
      const char* font_path = font.getFontFilePath();
      if (std::string(font_path).find("/system/fonts") == std::string::npos) {
        non_system++;
        theme_font = std::move(font);
      }
    }
    if (non_system > 1) {
      // have no idea what happened
      return false;
    } else if (non_system == 1) {
      theme_typeface_ = Make(std::move(theme_font));
    } else {
      std::string theme_font_path_candidate =
          "/data/skin/fonts/DroidSansChinese.ttf";

      auto data = Data::MakeFromFileMapping(theme_font_path_candidate.c_str());
      if (!data) {
        theme_font_path_candidate =
            "data/system/theme/fonts/Roboto-Regular.ttf";
        data = Data::MakeFromFileMapping(theme_font_path_candidate.c_str());
      }
      if (data) {
        FontArguments font_args;
        font_args.SetCollectionIndex(0);
        theme_typeface_ = TypefaceFreeType::Make(data, font_args);
      }

      // Reset theme font if it is variation font.
      // Because if the theme font is a variation font, we can either manipulate
      // the theme font as configured for the default font in the xml, or be
      // free to create its variants. However, we currently do not have enough
      // information to determine which is correct.
      if (theme_typeface_ && theme_typeface_->IsVariationTypeface()) {
        theme_typeface_ = nullptr;
        FontFamily copy_default("", family.is_fallback_font);
        copy_default.names = family.names;
        copy_default.languages = family.languages;
        copy_default.fonts = family.fonts;
        for (auto& font_file : copy_default.fonts) {
          font_file.file_name = theme_font_path_candidate;
        }
        copy_default.variant = family.variant;
        copy_default.order = family.order;
        copy_default.fallback_for = family.fallback_for;
        theme_font_style_set_ =
            std::make_unique<FontStyleSetAndroid>(copy_default);
      }
    }

    return theme_typeface_ != nullptr ||
           (theme_font_style_set_ && theme_font_style_set_->Count() > 0);
  }

  std::shared_ptr<TypefaceFreeType> Make(SystemFont font) {
    if (!font) {
      return nullptr;
    }

    std::string full_path = font.getFontFilePath();
    auto data = Data::MakeFromFileMapping(full_path.c_str());
    if (!data) {
      return nullptr;
    }

    VariationPosition position;
    for (size_t i = 0; i < font.getAxisCount(); i++) {
      uint32_t tag = font.getAxisTag(i);
      position.AddCoordinate(tag, font.getAxisValue(i));
    }
    FontArguments font_args;
    font_args.SetCollectionIndex(font.getCollectionIndex())
        .SetVariationDesignPosition(position);
    std::shared_ptr<TypefaceFreeType> typeface =
        TypefaceFreeType::Make(data, font_args);
    return typeface;
  }

  // acquire lock before getting state
  bool IsValid() { return valid_; }

  bool valid_ = false;
  std::vector<std::shared_ptr<FontStyleSetAndroid>> style_sets_;
  std::shared_ptr<FontStyleSet> default_style_set_ = nullptr;
  std::vector<NameToFamily> name_to_family_map_;
  std::vector<NameToFamily> fallback_name_to_family_map_;

  std::shared_ptr<TypefaceFreeType> theme_typeface_ = nullptr;
  std::shared_ptr<FontStyleSetAndroid> theme_font_style_set_ = nullptr;

  friend std::shared_ptr<FontManager> FontManager::RefDefault();
};

}  // namespace

std::shared_ptr<FontManager> FontManager::RefDefault() {
  static std::mutex mutex;
  static std::shared_ptr<FontManagerAndroid> instance;

  std::lock_guard<std::mutex> lock(mutex);

  if (!instance || !instance->IsValid()) {
    instance = std::make_shared<FontManagerAndroid>();
  }

  return instance;
}

}  // namespace skity
