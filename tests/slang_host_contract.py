"""Offline SF3 host-integration contract check; source-only, no game/GPU/build.
This guards the merge's cross-file contracts, not real UI/layout or GPU semantics."""
from pathlib import Path
import ast
import re

ROOT = Path(__file__).resolve().parents[1]
def source(rel): return (ROOT / rel).read_text(encoding='utf-8')
def body(s, begin, end):
    a = s.index(begin)
    return s[a:s.index(end, a + len(begin))]
def insist(condition, name):
    if not condition: raise AssertionError(name)
    print('PASS', name)

window = source('runtime/host/window.cpp')
menu = source('runtime/host/menu.cpp')
header = source('runtime/host/menu.h')
config = source('runtime/host/config.cpp')
config_h = source('runtime/host/config.h')
adapter = source('runtime/gpu/slang_adapter.cpp')
screen = source('runtime/gpu/screen_filter.cpp')

# Cross-file IDs, locales and saved config compatibility. No execution of menu.py.
enum = body(window, 'ID_TEXTURE = 11000', 'static_assert')
ids = {k: int(v) for k,v in re.findall(r'(ID_\w+)\s*=\s*(\d+)', enum)}
ranges = {'3d':range(ids['ID_TEXTURE'],ids['ID_TEXTURE']+3),
          '2d':range(ids['ID_TEXTURE2D'],ids['ID_TEXTURE2D']+7),
          'imported':range(ids['ID_IMPORTED'],ids['ID_IMPORTED']+4),
          'crt':range(ids['ID_SCREEN_EFFECT']+2,ids['ID_SCREEN_EFFECT']+3),
          'slang':range(ids['ID_SLANG'],ids['ID_SLANG']+1),
          'params':range(ids['ID_SLANG_PARAMS'],ids['ID_SLANG_PARAMS']+1),
          'runtime_help':range(ids['ID_SLANG_RUNTIME_HELP'],ids['ID_SLANG_RUNTIME_HELP']+1),
          'refresh':range(ids['ID_SIXTY'],ids['ID_SIXTY']+2)}
all_ids = [i for rr in ranges.values() for i in rr]
insist(len(all_ids)==len(set(all_ids)) and ids['ID_TEXTURE2D']==12000 and ids['ID_SIXTY']==14000,
       'disjoint native filter/media/refresh IDs')
insist('TABS, TAB_UNIT = TABS, TAB_SHADER' in header
       and 'const wchar_t* const kTab[TABS]' in menu and 'i < TABS' in menu,
       'six top-level tabs, Shader hidden child')
insist('M_DETAIL, M_TEXTURE2D, M_TEXTURE, M_SIXTY, M_FILTER, M_SHADER_PARAMS' in menu
       and 'case M_FILTER: c.text=screen_name(screen_choice())' in menu
       and 'screen_choose(std::clamp(screen_choice()+d,0,3))' in menu
       and 'case ID_SHARP: screen_choose(0)' in window and 'case ID_SMOOTH: screen_choose(1)' in window,
       'one native/overlay screen selector, independent material and refresh')
insist('shader_edit_finish(apply)' in body(menu,'static void go(','void menu_begin')
       and 'menu_shader_cancel()' in body(menu,'void menu_close()','bool menu_on_keys')
       and 'g_page==TAB_SHADER ? (int)TAB_PICTURE' in menu
       and 'menu_close();' in body(window,'void menu_set(bool open)','static std::wstring enemy_name')
       and 'menu_close();' in body(window,'static void finish_shader_owner()','static void window_thread()'),
       'Shader live preview exits cancel; Apply is explicit')
insist('row==0 || row==1) go(TAB_PICTURE,M_SHADER_PARAMS,row==0)' in menu
       and 'shader_edit_reset()' in menu and 'shader_edit_step(row,1)' in menu,
       'parameter apply/cancel/reset/step route')

tokens = re.search(r'kTexture2d\[\]\s*=\s*\{([^}]+)\}',config)[1]
insist(re.findall(r'"([^"]+)"',tokens)==['nearest','scale2x','mmpx','easu','easu_rcas_weak','easu_rcas_medium','easu_rcas_strong']
       and '{"sixty", &Config::sixty, 0, 1}' in config and '{"fill", &Config::fill, 0, 1}' in config
       and 'post == 1 ? "crt" : g_conf.filter ? "smooth" : "sharp"' in config
       and 'int update_check = 0;' in config_h,'saved selector tokens and previous safe defaults')

# Source provenance is tied to successful actual composition, not desired or stale input.
auth = body(window,'static bool source_allows_activate()','static ScreenFilter g_screen')
insist(set(re.findall(r'SourceKind::(\w+)',auth))=={'Real','RealRedraw','Software'},
       'generated/unknown excluded from activation admission')
render = body(window,'static bool render(VideoState& s','static HMENU g_bar')
insist(render.index('if (!ok) return false;')<render.index('g_source_kind = ours ? SourceKind::Generated')
       and 'g_renderer.keep(s, scale, side)' in render and 'g_renderer.draw(ours ? half : s' in render
       and 'g_source_epoch=s.epoch; g_source_field=s.field;' in render
       and render.index('if (again &&')<render.index('g_source_kind = ours ? SourceKind::Generated'),
       'real/generated provenance follows successful actual renderer draw')
draw = body(window,'static bool draw(bool timed)','// ---- the window\'s thread')
insist('&g_slang, (uint64_t)g_draw_field, source_allows_activate()' in draw
       and 'field,allow_activate)' in screen
       and 'if(allow_activate && p.result)' in adapter,
       'generated frames cannot take ready chain at window/bridge/adapter layers')
present = body(draw,'HRESULT hr = g_swap->Present(1, 0);','if (hr == DXGI_STATUS_OCCLUDED)')
insist('g_draw_presented=hr==S_OK;' in present and
       re.search(r'if\(g_draw_presented && g_srv && source_allows_activate\(\)\)\s*\{\s*auto st=slang_status\(\);\s*slang_commit_active\([^;]+\);\s*apply_after_draw\([^;]+\);\s*\}',present)
       and window.count('slang_commit_active(')==2 and window.count('apply_after_draw(')==2,
       'new active profile and Apply both gated by authentic successful S_OK, sole call sites')
insist(window.count('g_slang_profile.enabled=true')==1 and
       'g_slang_profile.enabled=true' in body(window,'static void slang_commit_active(','static ScreenFilterResult'),
       'active profile persistence only via gated commit')
insist('kind=%s source_epoch=%llu source_field=%llu draw_seq=%llu present_seq=%llu' in window
       and 'g_source_epoch=s.epoch' in window and 'D3D11_ASYNC_GETDATA_DONOTFLUSH' in window,
       'real-source versus draw/present sequence evidence; nonblocking delayed GPU queries')
insist('imported::choose_switch' in window and 'MB_DEFBUTTON2' in window
       and 'sf3_finish_switch()' in window and 'g_window_thread.join()' in window,
       'imported title confirmation and ordered shutdown code retained')
# Legacy CUE admission must inspect original media, not translation overlays.
disc = body(window,'static bool disc_is_ours(const std::string& cue) {','static ')
insist('cdrom_read_disc(150, raw)' in disc and 'cdrom_read(' not in disc,
       'legacy CUE identity uses raw original sector, not translated overlay')
ast.parse(source('tests/menu.py'))
print('PASS future menu QA script parses (not executed)')

policy=source('runtime/gpu/slang_runtime_policy.h')
load=body(adapter,'bool open(const fs::path& root)','bool ok(libra_error_t e)')
insist(load.index('module_identities(file.h,sys,false)')<load.index('LoadLibraryExW')<load.index('same_identity(file.h,dll)')<load.index('GetProcAddress') and
       'LOAD_LIBRARY_SEARCH_SYSTEM32);' in load and 'win32_error=GetLastError();' in load and
       'LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR' not in load and 'module_identities(file.h,sys,true)' in load,
       'verified file identity pre/post admission; exact System32-only loader')
compile=body(adapter,'Result compile(Job job)','void run()')
insist(compile.index('verified(root,preset_rel')<compile.index('a.open(root)') and
       compile.index('verified(root,source_rel')<compile.index('a.open(root)'),
       'fixed package inputs checked before optional dependency diagnosis')
copy=body(window,'void copy_runtime_help_url()','std::wstring screen_status() {')
insist('if(!shader_runtime_help_available())return;' in copy and 'SetClipboardData(CF_UNICODETEXT,mem)' in copy and
       'kSlangRuntimeDownload' in copy and all(s not in copy for s in ('ShellExecute','CreateProcess','WinHttp','URLDownload')) and
       'https://aka.ms/vc14/vc_redist.x64.exe' in policy and
       window.count('copy_runtime_help_url();')==1 and menu.count('copy_runtime_help_url();')==1,
       'only explicit native and overlay copy actions, official fixed x64 URL, no auto launch')
insist('SlangFailure::RuntimeMissing' in window and 'SlangFailure::RuntimeOld' in window and
       'SlangFailure::CompilerMissing' in window and 'shader_runtime_help_available()' in menu and
       'slang_runtime_help(st.failure)' in window and 's.win32_error=p.win32_error' in adapter,
       'typed, evidence-limited shared Runtime diagnosis and D3D compiler distinction')
