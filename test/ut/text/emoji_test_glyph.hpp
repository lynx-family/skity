// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef TEST_UT_TEXT_EMOJI_TEST_GLYPH_HPP
#define TEST_UT_TEXT_EMOJI_TEST_GLYPH_HPP

#include <skity/text/glyph.hpp>

namespace skity::test {

struct EmojiTestGlyph {
  const char* font_path;
  Unichar codepoint;
};

#if defined(SKITY_WIN)
// The embedded PNG strike also works with DirectWrite on Windows Server 2022.
inline constexpr EmojiTestGlyph kTestEmoji{
    SKITY_FONT_DIR "fonts/resources/NotoColorEmojiFlags.ttf", 0x1F1FA};
inline constexpr auto kAlphaTestEmoji = kTestEmoji;
#else
inline constexpr EmojiTestGlyph kTestEmoji{
    SKITY_FONT_DIR "fonts/resources/NotoColorEmoji.ttf", 0x1F600};
// The banana has opaque pixels with different red and blue channels.
inline constexpr EmojiTestGlyph kAlphaTestEmoji{kTestEmoji.font_path, 0x1F34C};
#endif

}  // namespace skity::test

#endif  // TEST_UT_TEXT_EMOJI_TEST_GLYPH_HPP
