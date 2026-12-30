#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>
#include "settings.hpp"

namespace oel::hud {

void init(HWND hwnd, HINSTANCE hInst, LauncherSettings* settings);
void shutdown();

bool is_open();
void open(int page = 0);
void close();

void paint(Gdiplus::Graphics& g, int win_w, int win_h);
bool on_mouse_move(int x, int y);
bool on_mouse_down(int x, int y);
bool on_mouse_up(int x, int y);
bool on_mouse_wheel(int x, int y, int delta);
bool on_key_down(WPARAM vk);
bool on_char(wchar_t ch);
bool on_command(WPARAM wp, LPARAM lp);
bool on_ctlcolor_edit(HDC hdc, HWND ctrl, LRESULT& out_brush);
bool on_app_msg(UINT msg, WPARAM wp, LPARAM lp);
void on_timer();

void refresh_status();
std::wstring status_text_brief();

} // namespace oel::hud
