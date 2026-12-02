#pragma once
#include <string>
namespace wireless {
void RemoveObsoleteSettings();
void SettingsMode(bool enabled);
std::string LocalInstructions();
bool RecoveryAuth(const std::string& value);
}
