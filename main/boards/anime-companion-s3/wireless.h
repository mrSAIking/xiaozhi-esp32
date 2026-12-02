#pragma once
#include <cJSON.h>
#include <string>
namespace wireless {
void RemoveObsoleteSettings();
void SettingsMode(bool enabled);
bool InSettings();
std::string LocalInstructions();
bool RecoveryAuth(const std::string& value);
void Status(cJSON* j);
void InitLog();
void VoiceLog(const char* text);
cJSON* Logs(unsigned after);
}
