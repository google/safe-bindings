extern "C" __attribute__((weak, visibility("default"))) int chdir(const char*) {
  return 0;
}
extern "C" __attribute__((visibility("default"))) int foo() { return 42; }
int main() { return foo(); }
