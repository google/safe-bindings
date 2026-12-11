#include "snowball_stemmer_wrap.h"

#include <array>
#include <string>

#include <gtest/gtest.h>
#include "absl/strings/string_view.h"

namespace security::stemmer {
namespace {

class SnowballStemmerTest : public ::testing::Test {
 protected:
  void VerifyUTF8Stem(SnowballStemmer* stemmer, const absl::string_view& word,
                      absl::string_view stem) {
    std::string actual_stem;

    EXPECT_TRUE(stemmer->StemUTF8(word, &actual_stem))
        << "Stemming \"" << word << "\" failed, either due to "
        << "an unsupported language or invalid encoding.";
    EXPECT_TRUE(stem == actual_stem)
        << "Lang code: " << stemmer->lang_code() << ", Expected stem \"" << stem
        << "\", Actual stem \"" << actual_stem << "\"";
  }
};

TEST_F(SnowballStemmerTest, TestUTF8Stemming) {
  SnowballStemmer en("en"), fr("fr"), de("de"), es("es"), nl("nl"), da("da");
  SnowballStemmer it("it"), sv("sv"), fi("fi"), no("no"), pt("pt"), ru("ru");
  SnowballStemmer id("id"), ta("ta"), lt("lt");

  VerifyUTF8Stem(&en, "abattement", "abatt");
  VerifyUTF8Stem(&en, "broadening", "broaden");
  VerifyUTF8Stem(&fr, "majestueuse", "majestu");
  VerifyUTF8Stem(&de, "kätzchen", "katzch");
  VerifyUTF8Stem(&es, "torpedearon", "torped");
  VerifyUTF8Stem(&nl, "lichtgevoeligheid", "lichtvoel");
  VerifyUTF8Stem(&it, "pronuncerà", "pronunc");
  VerifyUTF8Stem(&de, "halstücher", "halstuch");
  VerifyUTF8Stem(&sv, "kloekornas", "kloek");
  VerifyUTF8Stem(&da, "undertrykkerens", "undertryk");
  VerifyUTF8Stem(&fi, "innostuessaan", "innostue");
  VerifyUTF8Stem(&fi, "edeltäjistään", "edeltäj");
  VerifyUTF8Stem(&no, "oppdaterte", "oppdater");
  VerifyUTF8Stem(&pt, "quimioterápicos", "quimioteráp");
  VerifyUTF8Stem(&ru, "валяется", "валя");
  VerifyUTF8Stem(&id, "berpemandangan", "pemandang");
  VerifyUTF8Stem(&id, "mempertanggungjawabkan", "tanggungjawab");
  VerifyUTF8Stem(&ta, "இக்கதையின்", "கதை");
  VerifyUTF8Stem(&ta, "அக்கரையில்", "கரை");
  VerifyUTF8Stem(&lt, "katėmis", "kat");
  VerifyUTF8Stem(&lt, "sūnuose", "sūn");
}

// The elemens of the array would ideally be `absl::string_view`s, but the
// `SnowballStemmer` constructor expects a null-terminated C-string, so we use
// const char*.
constexpr auto kSupportedLanguages = std::to_array<const char*>({
    "en", "fr", "de", "es", "nl", "it", "ru", "sv", "da", "fi", "no", "pt",
    "hu", "ro", "tr", "ca", "eu", "ga", "cs", "hy", "id", "ta", "lt",
});

TEST_F(SnowballStemmerTest, TestSupportedLanguages) {
  for (const char *lang : kSupportedLanguages) {
    EXPECT_TRUE(SnowballStemmer(lang).IsSupportedLanguage());
  }
  EXPECT_FALSE(SnowballStemmer("foo").IsSupportedLanguage());
}

TEST_F(SnowballStemmerTest, StemDefaultConstructedStringView) {
  SnowballStemmer en("en");
  std::string output = "non_empty";
  EXPECT_TRUE(en.StemUTF8(absl::string_view(), &output));
  EXPECT_EQ(output, "");
}

}  // namespace
}  // namespace security::stemmer
