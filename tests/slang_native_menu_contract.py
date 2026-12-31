from pathlib import Path
import re,sys
p=Path(__file__).resolve().parents[1]
s=(p/'runtime/host/window.cpp').read_text(encoding='utf-8')
predicate=s[s.index('static bool shader_edit_ready('):s.index('bool shader_edit_live()')]
line=next(x.strip() for x in s.splitlines() if 'EnableMenuItem(m, ID_SLANG_PARAMS,' in x)
assert 'shader_params_ready() ? MF_ENABLED : MF_GRAYED' in line
assert re.search(r'add\(ID_SLANG_PARAMS,.*\);\s*'+re.escape(line),s)
assert 'bool shader_params_ready() { return shader_edit_ready(slang_status()); }' in s
assert 'if(shader_params_ready()) { menu_set(true); menu_show_shader(); }' in s
assert 'WM_INITMENUPOPUP:' in s and 'bar_fill((HMENU)a, i)' in s
assert 'if(shader_runtime_help_available())add(ID_SLANG_RUNTIME_HELP' in s
src=r'''
#include <windows.h>
#include <vector>
#include <cstdio>
enum class SlangPhase{Loading,Compiling,Ready,Active,Failed,Disabled};
struct SlangStatus{bool requested=true,active=true; SlangPhase phase=SlangPhase::Active; unsigned generation=1;std::vector<int> params{1};};
bool g_pending_apply=false; unsigned g_slang_committed=1; struct {bool external=true;} g_screen_last;
''' + predicate + r'''
SlangStatus st;
bool shader_params_ready(){return shader_edit_ready(st);}
constexpr int ID_SLANG_PARAMS=13006,ID_SLANG_RUNTIME_HELP=13007;
int main(){
 HMENU m=CreatePopupMenu();if(!m)return 2;
 if(!AppendMenuW(m,MF_STRING,ID_SLANG_PARAMS,L"Params")||!AppendMenuW(m,MF_STRING,ID_SLANG_RUNTIME_HELP,L"Help"))return 3;
 unsigned cases=0;
 auto check=[&](bool expected){
     '''+line+r'''
   MENUITEMINFOW info{sizeof info,MIIM_STATE}; if(!GetMenuItemInfoW(m,ID_SLANG_PARAMS,FALSE,&info))return false;
   bool enabled=(info.fState&MFS_GRAYED)==0;
   MENUITEMINFOW help{sizeof help,MIIM_STATE};if(!GetMenuItemInfoW(m,ID_SLANG_RUNTIME_HELP,FALSE,&help))return false;
   ++cases;return enabled==expected && (help.fState&MFS_GRAYED)==0;
 };
 if(!check(true))return 4;
 for(auto phase:{SlangPhase::Loading,SlangPhase::Compiling,SlangPhase::Ready,SlangPhase::Failed,SlangPhase::Disabled}){
   st.phase=phase;if(!check(false))return 5;
 }
 st.phase=SlangPhase::Active;st.active=false;if(!check(false))return 6;
 st.active=true;st.requested=false;if(!check(false))return 7;
 st.requested=true;st.params.clear();if(!check(false))return 8;
 st.params.resize(33);if(!check(false))return 9;
 st.params.resize(1);st.generation=2;if(!check(false))return 10;
 st.generation=1;g_screen_last.external=false;if(!check(false))return 11;
 g_screen_last.external=true;g_pending_apply=true;if(!check(false))return 12;
 g_pending_apply=false;if(!check(true))return 13;
 DestroyMenu(m);std::printf("%u native HMENU state cases passed\n",cases);return 0;
}
'''
out=Path(sys.argv[1]);out.write_text(src,encoding='utf-8')
print('PASS native menu exact readiness, refresh, guard and independent runtime help; synthetic source generated')
