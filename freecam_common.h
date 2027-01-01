// Shared free-camera code (README.md). Include this one header; add the repository's top folder to the include path.
#pragma once
#define FC_COMMON_VERSION 57   // raise on any change that alters behaviour; each game logs the version it was built with
#ifndef FC_VERSION
#define FC_VERSION dev         // the release's date (2026.12.29), set by version.bat
#endif
#define FC_TEXT2(x) #x
#define FC_TEXT(x) FC_TEXT2(x)
#define FC_VERSION_TEXT FC_TEXT(FC_VERSION)
#include "fc_log.h"
#include "fc_proxy.h"
#include "fc_settings.h"
#include "fc_input.h"
#include "fc_import.h"
#include "fc_pad.h"
#include "fc_controls.h"
#include "fc_frame.h"
#include "fc_overlay.h"
#include "fc_panel.h"
