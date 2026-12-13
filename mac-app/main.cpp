// Windowed macOS host for the same translated code, for testing without a phone.

#include <rex/app/title_app.h>

#include "generated/default/specops_init.h"
#include "renderer_options.h"

void StartInputScript();  // input_script.cpp

class SpecOpsApp : public rex::app::TitleApp {
 public:
  SpecOpsApp() : TitleApp("specops", kPPCImageConfig) {
    // SPECOPS_BACKGROUND_SHADERS=1 or 0 stands for the switch in the iOS app's settings.
    const char* background = std::getenv("SPECOPS_BACKGROUND_SHADERS");
    specops::ConfigureShaders(background ? *background == '1' : specops::kBackgroundByDefault);
  }

 protected:
  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    StartInputScript();
    return TitleApp::OnTitleLaunch(title);
  }
};

REX_TITLE_APP(SpecOpsApp)
