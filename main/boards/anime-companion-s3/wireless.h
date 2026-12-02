#pragma once
#include <cJSON.h>
#include <string>
namespace wireless {
void StartRadio();
void SettingsMode(bool enabled);
bool InSettings();
std::string RecoveryCode();
std::string LocalInstructions();
bool RecoveryAuth(const std::string& value);
const char* Configure(const cJSON* j);
void Status(cJSON* j);
void InitLog();
void VoiceLog(const char* text);
cJSON* Logs(unsigned after);
}
