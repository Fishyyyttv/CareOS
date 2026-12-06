#!/bin/bash
# Write apps/qa_web_cfg.h for a QA_WEB build.
#   bash qa/next/web-cfg.sh <url> [css-selector-to-click] [text-to-type]
# The selector must not contain single quotes.
cd "$(dirname "$0")/../.."
esc() { local v="${1//\\/\\\\}"; printf '%s' "${v//\"/\\\"}"; }
{
  echo "/* written by qa/next/web-cfg.sh -- not committed */"
  echo "#define QA_WEB_URL \"$(esc "$1")\""
  echo "#define QA_WEB_CLICK \"$(esc "${2:-}")\""
  echo "#define QA_WEB_CLICK_JS \"'$(esc "${2:-}")'\""
  echo "#define QA_WEB_TYPE \"$(esc "${3:-}")\""
} > apps/qa_web_cfg.h
touch gui/gui.c apps/app_browser.c
cat apps/qa_web_cfg.h
