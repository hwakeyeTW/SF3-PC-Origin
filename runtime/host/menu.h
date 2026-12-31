// SF3-PC-Origin - the menu inside the game: its tabs, how they are drawn and used. The settings themselves are window.cpp's and tune_menu.cpp's.
#pragma once
#include "input.h"
#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <string>
enum Tab { TAB_GAME, TAB_PICTURE, TAB_SOUND, TAB_LANG, TAB_TUNE, TAB_KEYS, TABS, TAB_UNIT = TABS, TAB_SHADER };      // six top tabs; Unit and Shader are child pages
void menu_begin(int x, int y);                  // it opens: the first tab, the first button. Where the mouse rests, which selects nothing yet
void menu_show(int tab, PadConf* guide = nullptr);          // guide: the key page's guided setup of that kind
void menu_show_shader();                        // Picture's parameter child, not a top-level tab
bool menu_is_shader();
void menu_shader_cancel();                      // native effect/page changes return to Picture
void menu_close();                              // any close/quit discards live unapplied preview
bool menu_on_keys();                            // the key page is shown, which wants the controllers for itself
void menu_nav(int nav, const PadConf* by, int repeats = 0);     // by: the controller it came from, null the keyboard; how often it has come again, held
bool menu_key(int vk, bool again);              // true: the key was for the menu alone
void menu_mouse(UINT message, float x, float y, int wheel = 0);
bool menu_redraw();                             // something has changed or moves
void menu_draw(ID2D1DeviceContext* d, IDWriteFactory* w, float width, float height, const std::wstring& status);       // the menu
void note_draw(ID2D1DeviceContext* d, IDWriteFactory* w, float width, float height);       // the short message, without the menu
bool note_on();
void note_longer(int ms);
void note_end();

// what window.cpp does for it
void menu_set(bool open);
void window_quit();
void set_fullscreen(bool on);
int  window_w(int times);                       // how wide the picture is at so many times 240 lines
void window_size();
void wide_toggle();
void speed_toggle();
void lang_set(int to);
void ui_set(int to);
std::wstring font_name(const std::string& face);
void font_step(int d);
std::wstring quick_time(bool last);             // when the quick save was made; empty: there is none
std::wstring times(int percent);
void party_open(bool alone);
// Shared native/overlay selection and window-owner-only parameter editing.
std::wstring texture2d_name(int n);
int screen_choice();
void screen_choose(int n);
std::wstring screen_name(int n);
std::wstring screen_status();
std::wstring screen_status_size();
bool shader_params_ready();
bool shader_runtime_help_available();
void copy_runtime_help_url();
bool shader_edit_live();
bool shader_edit_begin();
void shader_edit_finish(bool apply);
void shader_edit_reset();
int shader_edit_rows();
std::wstring shader_edit_name(int row);
std::wstring shader_edit_value(int row);
bool shader_edit_can(int row, int direction);
void shader_edit_step(int row, int direction);
inline const int kSpeeds[] = {100, 110, 120, 130, 140, 150, 175, 200, 250, 300}, kEnemySpeeds[] = {100, 150, 200, 300};
