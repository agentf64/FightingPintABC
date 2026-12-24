#include "plugin.hpp"
#include "ABCVoiceProtocol.hpp"
#include <algorithm>
#include <string>
#include <array>
#include <cmath>

struct ABCVoice16 : Module {
    enum {OUTPUTS_LEN=32};
    enum {PARAMS_LEN=32};
    bool adEnabled=true;
    float envelope[16][16] = {};
    float previousGate[16][16] = {};
    int phase[16][16] = {}; // 0 idle, 1 attack, 2 decay
    enum {LINK_LIGHT,VOICE_LIGHTS, LIGHTS_LEN=17};
    bool darkPanel=true;
    bool playChordSymbols=false;
    int previousChordEvent=-1;
    bool previousChordActive=false;
    ABCVoice16() {
        config(PARAMS_LEN,0,OUTPUTS_LEN,LIGHTS_LEN);
        for(int i=0;i<16;i++) {
            configOutput(i*2,"Voice "+std::to_string(i+1)+" V/Oct");
            configOutput(i*2+1,"Voice "+std::to_string(i+1)+" gate / A-D envelope");
            configParam(i*2,0.001f,2.f,0.005f,"Voice "+std::to_string(i+1)+" attack"," s");
            configParam(i*2+1,0.005f,5.f,0.25f,"Voice "+std::to_string(i+1)+" decay"," s");
        }
        leftExpander.producerMessage=new ABCVoiceFrame;
        leftExpander.consumerMessage=new ABCVoiceFrame;
    }
    ~ABCVoice16() override {
        delete (ABCVoiceFrame*)leftExpander.producerMessage;
        delete (ABCVoiceFrame*)leftExpander.consumerMessage;
    }
    void process(const ProcessArgs& args) override {
        bool linked=leftExpander.module && leftExpander.module->model==modelABCSequencer;
        auto* frame=linked ? (const ABCVoiceFrame*)leftExpander.consumerMessage : nullptr;
        linked=linked && frame && frame->magic==0x41424356;
        lights[LINK_LIGHT].setBrightness(linked?1.f:0.f);
        bool chordActive=linked && frame->running && playChordSymbols && frame->chordPresent && !frame->finalVoiceReserved && frame->chordChannels>0;
        bool chordChanged=chordActive && (!previousChordActive || previousChordEvent!=frame->chordEventIndex);
        for(int v=0;v<16;v++) {
            bool useChords=(v==15 && linked && playChordSymbols && frame->chordPresent && !frame->finalVoiceReserved);
            bool present=linked && (frame->present[v] || useChords);
            lights[VOICE_LIGHTS+v].setBrightness(present?1.f:0.f);
            int n=linked && frame->running ? std::max(0,std::min(16,useChords?frame->chordChannels:frame->channels[v])) : 0;
            outputs[v*2].setChannels(std::max(1,n));
            outputs[v*2+1].setChannels(std::max(1,n));
            for(int c=0;c<std::max(1,n);c++) {
                outputs[v*2].setVoltage(n?(useChords?frame->chordPitch[c]:frame->pitch[v][c]):0.f,c);
                float gate=n?(useChords?frame->chordGate[c]:frame->gate[v][c]):0.f;
                bool rising=gate>1.f && previousGate[v][c]<=1.f;
                previousGate[v][c]=gate;
                if(rising || (useChords && chordChanged && gate>1.f)) {phase[v][c]=1;envelope[v][c]=0.f;}
                if(!linked || !frame->running || c>=n) {phase[v][c]=0;envelope[v][c]=0.f;previousGate[v][c]=0.f;}
                if(phase[v][c]==1) {
                    float attack=std::max(.001f,params[v*2].getValue());
                    envelope[v][c]+=args.sampleTime/attack;
                    if(envelope[v][c]>=1.f) {envelope[v][c]=1.f;phase[v][c]=2;}
                } else if(phase[v][c]==2) {
                    float decay=std::max(.005f,params[v*2+1].getValue());
                    envelope[v][c]-=args.sampleTime/decay;
                    if(envelope[v][c]<=0.f) {envelope[v][c]=0.f;phase[v][c]=0;}
                }
                outputs[v*2+1].setVoltage(adEnabled?envelope[v][c]*10.f:gate,c);
            }
            for(int c=std::max(1,n);c<16;c++) {phase[v][c]=0;envelope[v][c]=0.f;previousGate[v][c]=0.f;}
        }
        previousChordActive=chordActive;
        previousChordEvent=chordActive?frame->chordEventIndex:-1;
    }
    json_t* dataToJson() override {
        json_t* root=json_object();json_object_set_new(root,"darkPanel",json_boolean(darkPanel));json_object_set_new(root,"playChordSymbols",json_boolean(playChordSymbols));json_object_set_new(root,"adEnabled",json_boolean(adEnabled));return root;
    }
    void dataFromJson(json_t* root) override {
        json_t* theme=json_object_get(root,"darkPanel");if(theme)darkPanel=json_is_true(theme);
        json_t* chord=json_object_get(root,"playChordSymbols");if(chord)playChordSymbols=json_is_true(chord);
        json_t* ad=json_object_get(root,"adEnabled");if(ad)adEnabled=json_is_true(ad);
    }
};

// Draw labels and panel color directly, leaving all patch-cable ports as native Rack widgets.
struct VoicePanel : Widget {
    ABCVoice16* module;
    VoicePanel(ABCVoice16* m):module(m) {box.size=Vec(32*RACK_GRID_WIDTH,RACK_GRID_HEIGHT);}
    void draw(const DrawArgs& args) override {
        bool dark=!module || module->darkPanel;
        NVGcolor bg=dark?nvgRGB(34,39,44):nvgRGB(223,226,226);
        NVGcolor ink=dark?nvgRGB(228,233,234):nvgRGB(37,45,51);
        nvgBeginPath(args.vg);nvgRect(args.vg,0,0,box.size.x,box.size.y);nvgFillColor(args.vg,bg);nvgFill(args.vg);
        nvgFontSize(args.vg,17);nvgFillColor(args.vg,ink);nvgTextAlign(args.vg,NVG_ALIGN_CENTER);
        nvgText(args.vg,box.size.x/2,27,"FIGHTING PINT  |  ABC VOICE 16",nullptr);
        nvgFontSize(args.vg,10);
        nvgText(args.vg,box.size.x/2,47,"LINK",nullptr);
                  for(int bank=0;bank<2;bank++) {
              float offset=bank?240.f:0.f;
              const float xs[]={offset+54.f,offset+103.f,offset+156.f,offset+208.f};
              const char* headers[]={"V/OCT","GATE","ATTACK","DECAY"};
              nvgFontSize(args.vg,10.f);
              nvgTextAlign(args.vg,NVG_ALIGN_CENTER);
              for(int j=0;j<4;j++) nvgText(args.vg,xs[j],78,headers[j],nullptr);
              for(int row=0;row<8;row++) {
                  int v=bank*8+row;
                  float y=99.f+row*30.f;
                  if(v==15) {

                      nvgBeginPath(args.vg);

                      nvgRoundedRect(args.vg,offset+4.f,y-13.f,232.f,26.f,4.f);

                      nvgFillColor(args.vg,dark?nvgRGB(232,235,239):nvgRGB(34,39,44));

                      nvgFill(args.vg);

                  }

                  nvgFillColor(args.vg,v==15?(dark?nvgRGB(34,39,44):nvgRGB(232,235,239)):ink);

                  nvgTextAlign(args.vg,NVG_ALIGN_CENTER);

                  nvgText(args.vg,offset+13.f,y+4.f,std::to_string(v+1).c_str(),nullptr);

                  nvgFillColor(args.vg,ink);
              }
          }
    }
};

struct ABCVoice16Widget : ModuleWidget {
    widget::SvgWidget* darkLogo=nullptr;
    widget::SvgWidget* lightLogo=nullptr;
    void step() override {
        ModuleWidget::step();
        auto* m=dynamic_cast<ABCVoice16*>(module);
        bool dark=!m||m->darkPanel;
        if(darkLogo)darkLogo->visible=dark;
        if(lightLogo)lightLogo->visible=!dark;
    }
    ABCVoice16Widget(ABCVoice16* module) {
        setModule(module);
        box.size=Vec(32*RACK_GRID_WIDTH,RACK_GRID_HEIGHT);
        addChild(new VoicePanel(module));
        // Original Fighting Pint artwork, theme-matched.
        auto* darkLogo=new widget::SvgWidget;
        darkLogo->setSvg(APP->window->loadSvg(asset::plugin(pluginInstance,"res/logo-dark.svg")));
        darkLogo->box.pos=Vec((box.size.x-48.f)/2.f,327);
        darkLogo->box.size=Vec(48,48);
        addChild(darkLogo);
        auto* lightLogo=new widget::SvgWidget;
        lightLogo->setSvg(APP->window->loadSvg(asset::plugin(pluginInstance,"res/logo-light.svg")));
        lightLogo->box.pos=Vec((box.size.x-48.f)/2.f,327);
        lightLogo->box.size=Vec(48,48);
        addChild(lightLogo);
        this->darkLogo=darkLogo;
        this->lightLogo=lightLogo;
        addChild(createLightCentered<MediumLight<GreenLight>>(Vec(240,58),module,ABCVoice16::LINK_LIGHT));
                  for(int v=0;v<16;v++) {
              int bank=v/8,row=v%8;
              float offset=bank?240.f:0.f;
              float y=99.f+row*30.f;
              addChild(createLightCentered<SmallLight<GreenLight>>(Vec(offset+28.f,y),module,ABCVoice16::VOICE_LIGHTS+v));
              addOutput(createOutputCentered<PJ301MPort>(Vec(offset+54.f,y),module,v*2));
              addOutput(createOutputCentered<PJ301MPort>(Vec(offset+103.f,y),module,v*2+1));
              addParam(createParamCentered<Trimpot>(Vec(offset+156.f,y),module,v*2));
              addParam(createParamCentered<Trimpot>(Vec(offset+208.f,y),module,v*2+1));
          }
    }
    void appendContextMenu(Menu* menu) override {
        ModuleWidget::appendContextMenu(menu);
        auto* m=dynamic_cast<ABCVoice16*>(module);
        if(!m)return;
        menu->addChild(createMenuLabel("A/D envelope"));
          menu->addChild(createCheckMenuItem("A/D Amp Chain (Gate output)", "", [m](){return m->adEnabled;},[m](){m->adEnabled=!m->adEnabled;}));
          menu->addChild(createMenuLabel("ABC chord symbols"));
        menu->addChild(createCheckMenuItem("Play ABC Chord Symbols on Voice 16", "", [m](){return m->playChordSymbols;},[m](){m->playChordSymbols=!m->playChordSymbols;}));
        menu->addChild(createMenuLabel("Voice 16 music takes priority"));
        menu->addChild(createMenuLabel("Panel theme"));
        menu->addChild(createCheckMenuItem("Dark", "", [m](){return m->darkPanel;},[m](){m->darkPanel=true;}));
        menu->addChild(createCheckMenuItem("Light", "", [m](){return !m->darkPanel;},[m](){m->darkPanel=false;}));
    }
};
Model* modelABCVoice16=createModel<ABCVoice16,ABCVoice16Widget>("ABCVoice16");
