#include <iostream>
#include <string>
#include <string_view>

#include "serde_json.h"
#include "serde_json_ignore_comments.h"

int main(int argc, char** argv) {
  std::string json_string = R"({
    // Example JSON with a comment
    "name": "John Doe",
    "age": 30,
    "is_student": false,
    "scores": [85, 92, 78]
  })";

  auto json_or = rust::ParseIgnoreComments(json_string);
  if (!json_or.has_value()) {
    std::cerr << "Failed to parse JSON: "
              << std::string_view(json_or.err().as_str()) << std::endl;
    return 1;
  }
  auto& json = *json_or;

  std::cout << "Parsed JSON: "
            << std::string_view(
                   rust::ToString(json).as_str())
            << std::endl;

  std::cout << "Sorted JSON: "
            << std::string_view(
                   rust::ToString(
                       json, {.sort_keys = true, .trailing_newline = true})
                       .as_str());

  std::cout << "Spaced JSON: "
            << std::string_view(
                   rust::ToString(
                       json, {.sort_keys = true, .spaced = true})
                       .as_str())
            << "\n";

  std::cout << "Pretty sorted JSON:\n"
            << std::string_view(
                   rust::ToStringPretty(
                       json, {.sort_keys = true, .trailing_newline = true})
                       .as_str());

  if (auto name = json["name"].as_str(); name.has_value()) {
    std::cout << "Name: " << std::string_view(*name) << std::endl;
  }

  std::cout << "Name (find_as_str): "
            << std::string_view(
                   json.find_as_str("name").value_or(rs::StrRef("Unknown")))
            << std::endl;

  if (auto age = json["age"].as_int64(); age.has_value()) {
    std::cout << "Age: " << *age << std::endl;
  }

  std::cout << "Age (find_as_int64): " << json.find_as_int64("age").value_or(-1)
            << std::endl;

  if (auto is_student = json["is_student"].as_bool(); is_student.has_value()) {
    std::cout << "Is student: " << (*is_student ? "yes" : "no") << std::endl;
  }

  if (json["scores"].is_array()) {
    std::cout << "Scores: ";
    for (const auto* score_json : json["scores"]) {
      if (auto score = score_json->as_int64(); score.has_value()) {
        std::cout << *score << " ";
      }
    }
    std::cout << std::endl;
  }

  if (const auto* first_score =
          rust::LookupPath(json, "scores", 0);
      first_score != nullptr) {
    if (auto score = first_score->as_int64(); score.has_value()) {
      std::cout << "First score (LookupPath): " << *score << std::endl;
    }
  }

  return 0;
}
