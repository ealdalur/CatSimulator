#include "Modules/ModuleManager.h"

class FCatSimulatorEditorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override {}
	virtual void ShutdownModule() override {}
};

IMPLEMENT_MODULE(FCatSimulatorEditorModule, CatSimulatorEditor)
