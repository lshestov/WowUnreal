#include "WowUI.h"
#include "LuaApi/LuaApiRegistry.h"

void FWowUIModule::StartupModule() {}
void FWowUIModule::ShutdownModule()
{
    WowLuaApi::ReleaseDisplaySettings();
}
IMPLEMENT_MODULE(FWowUIModule, WowUI);
