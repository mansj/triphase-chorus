// ui_test.cpp - render the editor to image files and exercise its controls (any OS).
//
// SPDX-License-Identifier: MIT
//
//   c++ -std=c++17 -I../../../framework -I../src ui_test.cpp -o ui_test && ./ui_test out_dir
// Writes out_dir/panel_*.ppm (convert to PNG with any image tool).
#include "../src/TriPhaseChorus.cpp"
#include "ui_panel.h"

#include <cstdio>
#include <string>

struct TestHost : tpui::ParamHost
{
    TriPhaseChorus p;
    int edits = 0, begins = 0, ends = 0;
    int numParams() override { return p.numParams(); }
    const char* paramName(int i) override { return p.param(i).name.c_str(); }
    const char* paramUnit(int i) override { return p.param(i).unit.c_str(); }
    int paramSteps(int i) override
    {
        const mpc::Param& q = p.param(i);
        return q.kind == mpc::Param::Kind::Bool ? 1 : q.kind == mpc::Param::Kind::Choice ? (int)q.choices.size() - 1 : 0;
    }
    float defaultNorm(int i) override { return p.param(i).toNormalised(p.param(i).def); }
    float getNorm(int i) override { return p.getNormalised(i); }
    std::string valueText(int i, float norm) override
    {
        std::string s;
        const float plain = p.param(i).toPlain(norm);
        if (!p.formatValue(i, plain, s)) s = p.param(i).display(plain);
        return s;
    }
    void beginEdit(int) override { ++begins; }
    void performEdit(int i, float v) override { ++edits; p.setNormalised(i, v); }
    void endEdit(int) override { ++ends; }
    int numPrograms() override { return p.numPrograms(); }
    std::string programName(int i) override { return p.programName(i); }
    void loadProgram(int i) override { p.setProgram(i); }
};

static void save(const tpui::Canvas& c, const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fprintf(f, "P6\n%d %d\n255\n", c.width(), c.height());
    const uint8_t* d = c.data();
    for (int i = 0; i < c.width() * c.height(); ++i) std::fwrite(d + 4 * i, 1, 3, f);
    std::fclose(f);
}

int main(int argc, char** argv)
{
    const std::string dir = argc > 1 ? argv[1] : ".";
    TestHost host;
    tpui::Panel panel(&host);
    int fails = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++fails; std::printf("FAIL %s\n", what); } };

    check(panel.update(), "first update renders");
    check(!panel.update(), "no change -> no re-render");
    save(panel.image(), dir + "/panel_default.ppm");

    // drag the RATE button up by 60 points
    const float rate0 = host.getNorm(3);
    panel.mouseDown(634 + 58 + 20, 62 + 12, false, false);
    panel.mouseDrag(0, 74 - 30, false);
    panel.mouseDrag(0, 74 - 60, false);
    panel.mouseUp();
    check(host.getNorm(3) > rate0 + 0.25f, "drag RATE up");
    check(host.begins == host.ends && host.edits >= 2, "begin/perform/end balanced");

    // double-click resets it
    panel.mouseDown(634 + 58 + 20, 62 + 12, true, false);
    check(std::fabs(host.getNorm(3) - host.defaultNorm(3)) < 1e-4f, "double-click -> default");

    // toggle compander off, select program 4 via its button, mix fader down
    panel.mouseDown(128 + 10, 196 + 20, false, false); panel.mouseUp();
    check(host.getNorm(9) < 0.5f, "compander toggled off");
    panel.mouseDown(222 + 3 * 31.5f + 10, 196 + 20, false, false); panel.mouseUp();
    check(std::fabs(host.p.get(6) - 150.0f) < 0.5f, "program 4 (Wide Strings) loaded");
    panel.mouseDown(98, 86 + 5, false, false); panel.mouseDrag(0, 86 + 35, false); panel.mouseUp();
    check(host.getNorm(1) < 0.6f, "mix fader dragged down");
    // dial adjusts the selected parameter (mix now)
    const float mix0 = host.getNorm(1);
    panel.mouseDown(262, 118, false, false); panel.mouseDrag(0, 118 - 52, false); panel.mouseUp();
    check(host.getNorm(1) > mix0 + 0.15f, "dial edits the selected parameter");
    // arrows select the next parameter, wheel over a button
    panel.mouseDown(262 + 34, 50, false, false);
    panel.wheel(634 + 3 * 58 + 20, 62 + 12, 3.0f);
    check(panel.update(), "changes re-render");
    save(panel.image(), dir + "/panel_edited.ppm");

    std::printf("%s: %d failures\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
