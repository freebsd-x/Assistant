#pragma once
// The Assistant's private folder, the Assistant's data folder (shared/app_data.h) (0700). The app is
// sandboxed: openStore() runs before the sandbox starts, and afterwards this
// folder is the one place on disk it can reach.

#include <string>

namespace assistant {

void openStore();
[[nodiscard]] int storeDir();   // the open folder, or -1
bool storeRead(const char* name, std::string& out);
// All of it or none of it, private to the user (0600).
bool storeWrite(const char* name, const std::string& data);
bool storeRemove(const char* name);

std::string trim(std::string s);

}  // namespace assistant
