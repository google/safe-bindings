#include <iostream>
#include <string>

#include "lz4.h"

int main() {
  std::string input = "hello world, hello world, lz4 safe bindings example!";

  std::cout << "Original: " << input << std::endl;

  security::lz4::VecU8 compressed = security::lz4::block::Compress(input);
  std::cout << "Compressed size: " << compressed.len() << " bytes" << std::endl;

  auto decompressed = security::lz4::block::Decompress(
      security::lz4::as_string_view(&compressed), input.size());
  if (!decompressed.ok()) {
    std::cerr << "Error decompressing: " << decompressed.status() << std::endl;
    return 1;
  }

  std::cout << "Decompressed: " << security::lz4::as_string_view(&*decompressed)
            << std::endl;

  return 0;
}
