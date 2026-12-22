#include "libstemmer.h"

#include <algorithm>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using snowball_stemmer_c::sb_stemmer;
using snowball_stemmer_c::sb_stemmer_delete;
using snowball_stemmer_c::sb_stemmer_length;
using snowball_stemmer_c::sb_stemmer_new;
using snowball_stemmer_c::sb_stemmer_stem;

TEST(SnowballStemTest, StemWord) {
  sb_stemmer* rust_stemmer = sb_stemmer_new("english", "");
  std::string word = "powered";
  const char* rust_stem_buf =
      sb_stemmer_stem(rust_stemmer, &(*word.begin()), word.size());
  std::string stem(rust_stem_buf, sb_stemmer_length(rust_stemmer));
  ASSERT_STREQ("power", stem.c_str()) << "Bad stem";
  sb_stemmer_delete(rust_stemmer);
}

TEST(SnowballStemTest, StemEmptyString) {
  sb_stemmer* rust_stemmer = sb_stemmer_new("english", "");
  std::string empty_string = "";
  const char* rust_stem_buf =
      sb_stemmer_stem(rust_stemmer, empty_string.data(), 0);
  std::string stem(rust_stem_buf, sb_stemmer_length(rust_stemmer));
  ASSERT_STREQ("", stem.c_str()) << "Bad stem";
  sb_stemmer_delete(rust_stemmer);
}

TEST(SnowballStemTest, InvalidUtf8AlgorithmNameReturnsNull) {
  sb_stemmer* rust_stemmer = sb_stemmer_new("\xff\xfe", nullptr);
  EXPECT_EQ(rust_stemmer, nullptr);
}

TEST(SnowballStemTest, DeleteAndLengthHandleNullptr) {
  sb_stemmer_delete(nullptr);
  EXPECT_EQ(sb_stemmer_length(nullptr), -1);
}

TEST(SnowballStemTest, GetAlgorithmNames) {
  const char** available_algorithms = snowball_stemmer_c::sb_stemmer_list();
  std::vector<std::string> expected_algorithms = {
      "danish",     "dutch",      "english", "finnish",    "french",
      "german",     "hungarian",  "italian", "norwegian",  "porter",
      "portuguese", "romanian",   "russian", "spanish",    "swedish",
      "turkish",    "catalan",    "basque",  "irish",      "czech",
      "armenian",   "indonesian", "tamil",   "lithuanian",
  };
  std::vector<std::string> available_list;
  for (int i = 0; available_algorithms[i] != nullptr; i++) {
    available_list.push_back(available_algorithms[i]);
  }

  for (const auto& expected : expected_algorithms) {
    ASSERT_TRUE(std::find(available_list.begin(), available_list.end(),
                          expected) != available_list.end())
        << "Missing expected algorithm: " << expected;
  }
}
