#include "oot3d_menu_model.h"
#include <cassert>
using namespace Oot3dNativeGame::Menu;
int main() {
    for (int source : {0,1}) {
        bool conflict = true;
        int applied = -1;
        Row row;
        row.Key = "Save conflict";
        row.Kind = RowKind::Choice;
        row.Choices = {"Use iCloud saves", "Use Apple TV saves"};
        row.ChoicePrompt = "Choose saves";
        row.Available = [&] { return conflict; };
        row.Write = [&](int value) {
            assert(applied == -1);
            applied = value;
            conflict = false;
            return WriteResult{};
        };
        Model menu(Document{{Tab{"Data",{row}},Tab{"General",{row}}}});
        menu.Open();
        auto press = [&](Input input) { menu.Update({},.02); menu.Update(input,.02); };
        for(int i=0;i<12;++i) {
            press({.TabNext=true});
            assert(menu.TabIndex()==1);
            press({.TabPrevious=true});
            assert(menu.TabIndex()==0);
        }
        assert(menu.FocusedRow()->Value==-1 && menu.FocusedRow()->ValueText()=="Choose saves");
        menu.OpenChoices();
        press({.Back=true});
        assert(applied==-1);
        menu.OpenChoices();
        if(source) press({.Down=true});
        press({.Confirm=true});
        assert(applied==source && !menu.FocusedRow()->Enabled);
        menu.OpenChoices();
        menu.SelectChoice(1-source);
        assert(applied==source);
    }
}
