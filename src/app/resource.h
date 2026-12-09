#pragma once

// Resource ids shared by resources/windows.rc and the app.

// Icons: numeric ids keep the order stable (index 0 = app, 1 = archive), as
// the Explorer menu entries refer to them by index.
#define IDI_APP 1
#define IDI_ARCHIVE 2

// Progress window
#define IDD_PROGRESS 100
#define IDC_P_TITLE 1001
#define IDC_P_SUBTITLE 1002
#define IDC_P_BAR 1003
#define IDC_P_ITEM 1004
#define IDC_P_PROCESSED_LABEL 1010
#define IDC_P_PROCESSED 1011
#define IDC_P_SPEED_LABEL 1012
#define IDC_P_SPEED 1013
#define IDC_P_TIME_LABEL 1014
#define IDC_P_TIME 1015
#define IDC_P_RATIO_LABEL 1016
#define IDC_P_RATIO 1017
#define IDC_P_ENGINE_LABEL 1018
#define IDC_P_ENGINE 1019

// Settings window
#define IDD_SETTINGS 200
#define IDC_S_TITLE 2001
#define IDC_S_INTRO 2002
#define IDC_S_SHELL_BOX 2010
#define IDC_S_SHELL_STATE 2011
#define IDC_S_SHELL_INSTALL 2012
#define IDC_S_SHELL_REMOVE 2013
#define IDC_S_SHELL_NOTE 2014
#define IDC_S_COMPRESS_BOX 2020
#define IDC_S_METHOD_LABEL 2021
#define IDC_S_METHOD 2022
#define IDC_S_ENGINE_LABEL 2023
#define IDC_S_ENGINE 2024
#define IDC_S_GPU 2025
#define IDC_S_COMPAT 2026
#define IDC_S_LANGUAGE_LABEL 2030
#define IDC_S_LANGUAGE 2031
#define IDC_S_LANGUAGE_NOTE 2032
