// Windowed macOS host for the same translated code, for testing without a phone.

#include <rex/app/title_app.h>

#include "generated/default/specops_init.h"
#include "renderer_options.h"

void StartInputScript();  // input_script.cpp

class SpecOpsApp : public rex::app::TitleApp {
 public:
  SpecOpsApp() : TitleApp("specops", kPPCImageConfig) {
    specops::PreferSynchronousShaderCompilation();
  }

 protected:
  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    StartInputScript();
    return TitleApp::OnTitleLaunch(title);
  }
};

REX_TITLE_APP(SpecOpsApp)
