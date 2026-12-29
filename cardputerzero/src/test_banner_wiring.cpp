// SPDX-License-Identifier: AGPL-3.0-only
// SPDX-FileCopyrightText: 2026 CYD32 contributors
// Events are dated with millis(). Every UI must pass the same clock to the
// banner queue. This check also runs when the CardputerZero UI is not built.
#include <fstream>
#include <iostream>
#include <string>

static int checkUi(const std::string &root, const std::string &file, int expected) {
  std::ifstream in(root + "/" + file);
  if (!in) {
    std::cerr << "Cannot read " << file << "\n";
    return 1;
  }
  int fails = 0, count = 0, refresh = 0, number = 0;
  std::string line;
  while (std::getline(in, line)) {
    number++;
    if (file == "src/ui.cpp" && line.find("void refreshPrio") == std::string::npos) {
      const size_t p = line.find("refreshPrio(");
      if (p != std::string::npos) {
        refresh++;
        if (line.compare(p, 19, "refreshPrio(millis(") != 0 ||
            line.compare(p, 21, "refreshPrio(millis())") != 0) {
          std::cerr << file << ":" << number << ": refreshPrio must receive millis()\n";
          fails++;
        }
      }
    }
    for (const char *op : {"prioQ->", "prioQ."}) {
      for (const char *fn : {"reset(", "tick(", "canDismiss(", "dismiss("}) {
        const std::string key = std::string(op) + fn;
        size_t p = 0;
        while ((p = line.find(key, p)) != std::string::npos) {
          p += key.size();
          count++;
          size_t end = p;
          int depth = 0;
          for (; end < line.size(); end++) {
            if (line[end] == '(') depth++;
            else if (line[end] == ')') {
              if (depth == 0) break;
              depth--;
            } else if (line[end] == ',' && depth == 0) break;
          }
          const std::string arg = line.substr(p, end - p);
          bool ok = arg == "millis()";
          if (file == "src/ui.cpp" && std::string(fn) == "tick(" && arg == "now") ok = true;
          if (!ok) {
            std::cerr << file << ":" << number << ": banner clock must be millis(), got " << arg << "\n";
            fails++;
          }
        }
      }
    }
  }
  if (count != expected) {
    std::cerr << file << ": expected " << expected << " banner clock calls, found " << count << "\n";
    fails++;
  }
  if (file == "src/ui.cpp" && refresh != 1) {
    std::cerr << file << ": expected one refreshPrio call, found " << refresh << "\n";
    fails++;
  }
  return fails;
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const std::string root = argv[1];
  int fails = checkUi(root, "cardputerzero/src/app.cpp", 3);
  fails += checkUi(root, "src/ui.cpp", 3);
  fails += checkUi(root, "src/ui_round.cpp", 4);
  std::cout << "banner wiring: " << fails << " failed\n";
  return fails ? 1 : 0;
}
