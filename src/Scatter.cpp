#include "plugin.hpp"
#include <random>
#include <cmath>
#include <algorithm>

static const int MAX_CHANNELS = 16;
static const int MAX_GATES    = 8;

// ─────────────────────────────────────────────────────────────────────────────
struct BurstChannel {
    std::mt19937 rng;

    int  schedule[MAX_GATES] = {};
    int  scheduleCount       = 0;
    int  clockTicks          = 0;
    int  gateCountdown       = 0;
    bool midBurst            = false;

    // Display data — written on audio thread, read on draw thread.
    // All ints/bools; torn reads are benign.
    int  dSchedule[MAX_GATES] = {};
    int  dCount               = 0;
    int  dMaxTick             = 1;
    int  dCurrentTick         = 0;
    bool dGateOn              = false;

    void seed(uint32_t s, int ch) {
        rng.seed(s ^ (static_cast<uint32_t>(ch) * 2654435761u));
    }

    void trigger(int countMax, int spreadTicks, float chaos,
                 float periodSamples, float gateFrac) {
        if (midBurst) return;

        std::uniform_int_distribution<int> cDist(1, std::max(1, countMax));
        int n = cDist(rng);

        float lo = std::max(1.f, spreadTicks * (1.f - chaos));
        float hi = std::max(lo,  spreadTicks * (1.f + chaos));
        std::uniform_int_distribution<int> sDist(
            static_cast<int>(std::round(lo)),
            static_cast<int>(std::round(hi)));

        scheduleCount = n;
        int tick = 0;
        for (int i = 0; i < n; i++) {
            schedule[i]  = tick;
            dSchedule[i] = tick;
            if (i < n - 1) tick += sDist(rng);
        }

        dCount       = n;
        dMaxTick     = (n > 1) ? schedule[n - 1] : 1;
        clockTicks   = 0;
        dCurrentTick = 0;
        midBurst     = true;

        // Gate 0 fires immediately (tick offset 0)
        int gl = std::max(1, static_cast<int>(periodSamples * gateFrac));
        gateCountdown = gl;
    }

    void onClock(float periodSamples, float gateFrac) {
        if (!midBurst) return;
        clockTicks++;
        dCurrentTick = clockTicks;

        int gl = std::max(1, static_cast<int>(periodSamples * gateFrac));
        for (int i = 0; i < scheduleCount; i++) {
            if (schedule[i] == clockTicks)
                gateCountdown = gl;
        }

        if (scheduleCount > 0 &&
            clockTicks > schedule[scheduleCount - 1] &&
            gateCountdown == 0)
            midBurst = false;
    }

    // Call every sample — returns gate voltage.
    float tick() {
        dGateOn = (gateCountdown > 0);
        float v = dGateOn ? 10.f : 0.f;
        if (gateCountdown > 0) gateCountdown--;

        // Clear between clock edges once gate releases after last scheduled tick
        if (midBurst && gateCountdown == 0 && scheduleCount > 0 &&
            clockTicks >= schedule[scheduleCount - 1])
            midBurst = false;

        return v;
    }
};

// ─────────────────────────────────────────────────────────────────────────────
struct Scatter : Module {
    enum ParamId {
        COUNT_PARAM,
        SPREAD_PARAM,
        CHAOS_PARAM,
        GATE_LEN_PARAM,
        SEED_PARAM,
        COUNT_CV_PARAM,
        SPREAD_CV_PARAM,
        PARAMS_LEN
    };
    enum InputId {
        CLOCK_INPUT,
        GATE_INPUT,
        RESET_INPUT,
        COUNT_CV_INPUT,
        SPREAD_CV_INPUT,
        INPUTS_LEN
    };
    enum OutputId {
        GATE_OUTPUT,
        OUTPUTS_LEN
    };
    enum LightId {
        LIGHTS_LEN
    };

    BurstChannel        channels[MAX_CHANNELS];
    dsp::SchmittTrigger clockTrig;
    dsp::SchmittTrigger resetTrig;
    dsp::SchmittTrigger gateTrig[MAX_CHANNELS];

    float    sampleRate         = 48000.f;
    float    clockPeriodSamples = 12000.f;
    int      samplesSinceClock  = 0;
    bool     clockValid         = false;
    uint32_t currentSeed        = 0;

    Scatter() {
        config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);

        configParam(COUNT_PARAM,  1.f, 8.f, 4.f, "Max Gates")->snapEnabled      = true;
        configParam(SPREAD_PARAM, 1.f, 8.f, 2.f, "Spread", " clk")->snapEnabled = true;
        configParam(CHAOS_PARAM,  0.f, 1.f, 0.3f, "Chaos");
        configParam(GATE_LEN_PARAM, 0.05f, 0.95f, 0.5f, "Gate Length", "%", 0.f, 100.f);
        configParam(SEED_PARAM,   0.f, 9999.f, 0.f, "Seed")->snapEnabled        = true;
        configParam(COUNT_CV_PARAM,  -1.f, 1.f, 0.f, "Count CV Attn");
        configParam(SPREAD_CV_PARAM, -1.f, 1.f, 0.f, "Spread CV Attn");

        configInput(CLOCK_INPUT,     "Clock");
        configInput(GATE_INPUT,      "Gate (poly)");
        configInput(RESET_INPUT,     "Reset");
        configInput(COUNT_CV_INPUT,  "Count CV");
        configInput(SPREAD_CV_INPUT, "Spread CV");

        configOutput(GATE_OUTPUT, "Gate (poly)");

        reseedAll(0);
    }

    void reseedAll(uint32_t s) {
        currentSeed = s;
        for (int c = 0; c < MAX_CHANNELS; c++) {
            channels[c].seed(s, c);
            channels[c].midBurst      = false;
            channels[c].gateCountdown = 0;
            channels[c].dCount        = 0;
        }
    }

    void process(const ProcessArgs& args) override {
        sampleRate = args.sampleRate;

        // Reset — re-seeds all channels from SEED knob
        if (resetTrig.process(inputs[RESET_INPUT].getVoltage(), 0.1f, 2.f))
            reseedAll(static_cast<uint32_t>(std::round(params[SEED_PARAM].getValue())));

        // Clock — measure period, advance all channel burst states
        bool clkEdge = clockTrig.process(inputs[CLOCK_INPUT].getVoltage(), 0.1f, 2.f);
        if (clkEdge) {
            if (samplesSinceClock > 0) {
                clockPeriodSamples = static_cast<float>(samplesSinceClock);
                clockValid = true;
            }
            samplesSinceClock = 0;
            float gl = params[GATE_LEN_PARAM].getValue();
            for (int c = 0; c < MAX_CHANNELS; c++)
                channels[c].onClock(clockPeriodSamples, gl);
        }
        samplesSinceClock++;

        // Read shared params once
        float countP  = params[COUNT_PARAM].getValue();
        float spreadP = params[SPREAD_PARAM].getValue();
        float chaosP  = params[CHAOS_PARAM].getValue();
        float glP     = params[GATE_LEN_PARAM].getValue();

        int numCh = std::max(1, inputs[GATE_INPUT].getChannels());
        outputs[GATE_OUTPUT].setChannels(numCh);

        for (int c = 0; c < numCh; c++) {
            bool trig = gateTrig[c].process(
                inputs[GATE_INPUT].getVoltage(c), 0.1f, 2.f);

            if (trig && !channels[c].midBurst) {
                float count = countP;
                if (inputs[COUNT_CV_INPUT].isConnected())
                    count += inputs[COUNT_CV_INPUT].getVoltage(c) / 10.f
                             * params[COUNT_CV_PARAM].getValue() * 7.f;
                int cMax = clamp(static_cast<int>(std::round(count)), 1, 8);

                float spread = spreadP;
                if (inputs[SPREAD_CV_INPUT].isConnected())
                    spread += inputs[SPREAD_CV_INPUT].getVoltage(c) / 10.f
                              * params[SPREAD_CV_PARAM].getValue() * 7.f;
                int sTicks = clamp(static_cast<int>(std::round(spread)), 1, 8);

                channels[c].trigger(cMax, sTicks, chaosP, clockPeriodSamples, glP);
            }

            outputs[GATE_OUTPUT].setVoltage(channels[c].tick(), c);
        }
    }

    json_t* dataToJson() override {
        json_t* rootJ = json_object();
        json_object_set_new(rootJ, "seed", json_integer(currentSeed));
        return rootJ;
    }

    void dataFromJson(json_t* rootJ) override {
        json_t* j = json_object_get(rootJ, "seed");
        if (j) reseedAll(static_cast<uint32_t>(json_integer_value(j)));
    }
};

// ─────────────────────────────────────────────────────────────────────────────
// Display
// ─────────────────────────────────────────────────────────────────────────────
struct BurstDisplay : LightWidget {
    Scatter* module;
    BurstDisplay() {}

    void draw(const DrawArgs& args) override {
        nvgScissor(args.vg, 0, 0, box.size.x, box.size.y);

        // Background
        nvgBeginPath(args.vg);
        nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
        nvgFillColor(args.vg, nvgRGB(15, 15, 20));
        nvgFill(args.vg);

        if (!module) {
            float xs[5] = {10.f, 35.f, 50.f, 100.f, 140.f};
            for (int i = 0; i < 5; i++) {
                nvgBeginPath(args.vg);
                nvgRect(args.vg, xs[i], 8.f, 4.f, box.size.y - 16.f);
                nvgFillColor(args.vg, nvgRGBA(130, 90, 200, 160));
                nvgFill(args.vg);
            }
            nvgResetScissor(args.vg);
            return;
        }

        int numCh  = std::max(1, module->outputs[Scatter::GATE_OUTPUT].getChannels());
        int dispCh = std::min(numCh, 8);
        float rowH = box.size.y / static_cast<float>(dispCh);

        for (int c = 0; c < dispCh; c++) {
            BurstChannel& ch = module->channels[c];
            float y0   = c * rowH + 1.f;
            float yH   = rowH - 2.f;
            float yMid = y0 + yH * 0.5f;

            if (ch.dGateOn) {
                nvgBeginPath(args.vg);
                nvgRect(args.vg, 0, y0, box.size.x, yH);
                nvgFillColor(args.vg, nvgRGBA(160, 90, 240, 28));
                nvgFill(args.vg);
            }

            nvgBeginPath(args.vg);
            nvgMoveTo(args.vg, 0,          yMid);
            nvgLineTo(args.vg, box.size.x, yMid);
            nvgStrokeColor(args.vg, nvgRGBA(60, 60, 75, 100));
            nvgStrokeWidth(args.vg, 0.5f);
            nvgStroke(args.vg);

            if (ch.dCount == 0) continue;

            float scale = box.size.x / static_cast<float>(ch.dMaxTick + 1);
            float barW  = std::max(2.f, scale * 0.45f);
            float barH  = yH * 0.65f;
            float barY  = y0 + (yH - barH) * 0.5f;

            for (int i = 0; i < ch.dCount; i++) {
                float x      = ch.dSchedule[i] * scale;
                bool  active = ch.midBurst && ch.dSchedule[i] == ch.dCurrentTick;
                NVGcolor col = active
                    ? nvgRGBA(215, 160, 255, 255)
                    : nvgRGBA(130, 90,  200, 200);
                nvgBeginPath(args.vg);
                nvgRect(args.vg, x, barY, barW, barH);
                nvgFillColor(args.vg, col);
                nvgFill(args.vg);
            }

            if (ch.midBurst) {
                float xPlay = ch.dCurrentTick * scale;
                nvgBeginPath(args.vg);
                nvgMoveTo(args.vg, xPlay, y0);
                nvgLineTo(args.vg, xPlay, y0 + yH);
                nvgStrokeColor(args.vg, nvgRGBA(255, 100, 100, 180));
                nvgStrokeWidth(args.vg, 1.f);
                nvgStroke(args.vg);
            }
        }

        nvgBeginPath(args.vg);
        nvgRect(args.vg, 0, 0, box.size.x, box.size.y);
        nvgStrokeColor(args.vg, nvgRGB(70, 70, 85));
        nvgStrokeWidth(args.vg, 1.f);
        nvgStroke(args.vg);

        nvgResetScissor(args.vg);
    }
};

// ─────────────────────────────────────────────────────────────────────────────
// Panel
// ─────────────────────────────────────────────────────────────────────────────
struct ScatterPanel : Widget {
    ScatterPanel(Vec size) { box.size = size; }

    void draw(const DrawArgs& args) override {
        float W  = box.size.x;
        float H  = box.size.y;
        float cx = W * 0.5f;

        // Background
        nvgBeginPath(args.vg);
        nvgRect(args.vg, 0, 0, W, H);
        nvgFillColor(args.vg, nvgRGB(0x2a, 0x2a, 0x2a));
        nvgFill(args.vg);

        // Inner face
        float inset = 4.f;
        nvgBeginPath(args.vg);
        nvgRoundedRect(args.vg, inset, inset, W - 2*inset, H - 2*inset, 5.f);
        nvgFillColor(args.vg, nvgRGB(0x22, 0x22, 0x22));
        nvgFill(args.vg);
        nvgStrokeColor(args.vg, nvgRGB(0x33, 0x33, 0x33));
        nvgStrokeWidth(args.vg, 1.f);
        nvgStroke(args.vg);

        // Display frame
        nvgBeginPath(args.vg);
        nvgRoundedRect(args.vg, 8.f, 24.f, W - 16.f, 62.f, 3.f);
        nvgFillColor(args.vg, nvgRGB(0x15, 0x15, 0x18));
        nvgFill(args.vg);
        nvgStrokeColor(args.vg, nvgRGB(0x50, 0x50, 0x60));
        nvgStrokeWidth(args.vg, 1.f);
        nvgStroke(args.vg);

        // Separator lines
        auto sep = [&](float y) {
            nvgBeginPath(args.vg);
            nvgMoveTo(args.vg, 5.f,     y);
            nvgLineTo(args.vg, W - 5.f, y);
            nvgStrokeColor(args.vg, nvgRGB(0x44, 0x44, 0x44));
            nvgStrokeWidth(args.vg, 0.8f);
            nvgStroke(args.vg);
        };
        sep(96.f);
        sep(207.f);
        sep(332.f);

        // Font
        std::shared_ptr<Font> font = APP->window->loadFont(
            asset::system("res/fonts/ShareTechMono-Regular.ttf"));
        if (!font) return;
        nvgFontFaceId(args.vg, font->handle);
        nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);

        // Title
        nvgFontSize(args.vg, 11.f);
        nvgFillColor(args.vg, nvgRGB(0xff, 0xff, 0xff));
        nvgText(args.vg, cx, 15.f, "SCATTER", NULL);

        // Row 1 knob labels (knobs at y=125)
        nvgFontSize(args.vg, 8.f);
        nvgFillColor(args.vg, nvgRGB(0x88, 0x88, 0x88));
        nvgText(args.vg,  40.f, 108.f, "COUNT",  NULL);
        nvgText(args.vg, 120.f, 108.f, "SPREAD", NULL);
        nvgText(args.vg, 200.f, 108.f, "CHAOS",  NULL);

        // Row 2 knob labels (knobs at y=175)
        nvgText(args.vg,  70.f, 158.f, "GATE LEN", NULL);
        nvgText(args.vg, 170.f, 158.f, "SEED",     NULL);

        // Input port labels (ports at y=250)
        nvgFontSize(args.vg, 7.f);
        nvgFillColor(args.vg, nvgRGB(0x77, 0x77, 0x77));
        nvgText(args.vg,  24.f, 230.f, "CLK",  NULL);
        nvgText(args.vg,  72.f, 230.f, "IN",   NULL);
        nvgText(args.vg, 120.f, 230.f, "RST",  NULL);
        nvgText(args.vg, 168.f, 230.f, "CNT",  NULL);
        nvgText(args.vg, 216.f, 230.f, "SPRD", NULL);

        // Output label (port at y=305)
        nvgFontSize(args.vg, 8.f);
        nvgFillColor(args.vg, nvgRGB(0xcc, 0xcc, 0xcc));
        nvgText(args.vg, 120.f, 288.f, "OUT", NULL);

        // VONK branding
        nvgFontSize(args.vg, 7.f);
        float vkBounds[4];
        nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);
        nvgTextBounds(args.vg, 0, 0, "VON",  NULL, vkBounds);
        float vonW  = vkBounds[2] - vkBounds[0];
        nvgTextBounds(args.vg, 0, 0, "VONK", NULL, vkBounds);
        float vonkW = vkBounds[2] - vkBounds[0];
        float vkX   = cx - vonkW * 0.5f;
        float vkY   = 362.f;
        nvgFillColor(args.vg, nvgRGB(0xf4, 0xf5, 0xf7));
        nvgText(args.vg, vkX,        vkY, "VON", NULL);
        nvgFillColor(args.vg, nvgRGB(0xc0, 0x84, 0xfc));
        nvgText(args.vg, vkX + vonW, vkY, "K",   NULL);
    }
};

// ─────────────────────────────────────────────────────────────────────────────
// Widget
// ─────────────────────────────────────────────────────────────────────────────
struct ScatterWidget : ModuleWidget {
    ScatterWidget(Scatter* module) {
        setModule(module);
        box.size = Vec(RACK_GRID_WIDTH * 16, RACK_GRID_HEIGHT);
        addChild(new ScatterPanel(box.size));

        // Screws
        addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, 0)));
        addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, 0)));
        addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
        addChild(createWidget<ScrewSilver>(Vec(box.size.x - 2 * RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

        // Burst pattern display
        BurstDisplay* display = new BurstDisplay();
        display->box.pos  = Vec(10, 26);
        display->box.size = Vec(220, 58);
        display->module   = module;
        addChild(display);

        // Row 1: COUNT | COUNT_CV attn | SPREAD | SPREAD_CV attn | CHAOS
        float row1Y = 125.f;
        addParam(createParamCentered<RoundBlackKnob>(Vec( 40, row1Y), module, Scatter::COUNT_PARAM));
        addParam(createParamCentered<Trimpot>       (Vec( 80, row1Y), module, Scatter::COUNT_CV_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(Vec(120, row1Y), module, Scatter::SPREAD_PARAM));
        addParam(createParamCentered<Trimpot>       (Vec(160, row1Y), module, Scatter::SPREAD_CV_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(Vec(200, row1Y), module, Scatter::CHAOS_PARAM));

        // Row 2: GATE_LEN | SEED
        float row2Y = 175.f;
        addParam(createParamCentered<RoundBlackKnob>(Vec( 70, row2Y), module, Scatter::GATE_LEN_PARAM));
        addParam(createParamCentered<RoundBlackKnob>(Vec(170, row2Y), module, Scatter::SEED_PARAM));

        // Inputs
        float portY = 250.f;
        addInput(createInputCentered<PJ301MPort>(Vec( 24, portY), module, Scatter::CLOCK_INPUT));
        addInput(createInputCentered<PJ301MPort>(Vec( 72, portY), module, Scatter::GATE_INPUT));
        addInput(createInputCentered<PJ301MPort>(Vec(120, portY), module, Scatter::RESET_INPUT));
        addInput(createInputCentered<PJ301MPort>(Vec(168, portY), module, Scatter::COUNT_CV_INPUT));
        addInput(createInputCentered<PJ301MPort>(Vec(216, portY), module, Scatter::SPREAD_CV_INPUT));

        // Output
        addOutput(createOutputCentered<PJ301MPort>(Vec(120, 305.f), module, Scatter::GATE_OUTPUT));
    }
};

Model* modelScatter = createModel<Scatter, ScatterWidget>("Scatter");
