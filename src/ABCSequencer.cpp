// ABCSequencer BUILD MARKER: 16HP-v13.28-scroll-editor (corrected arrow directions, one-click LCD delete)
#include "plugin.hpp"
#include "ABCVoiceProtocol.hpp"
#include <osdialog.h>
#include <fstream>
#include <iterator>
#include <array>
#include <vector>
#include <memory>
#include <atomic>
#include <cmath>
#include <cctype>
#include <algorithm>
#include <cstdlib>
#include <string>

static const int SONG_COUNT = 4;

struct NoteEvent {
	double start = 0, duration = 0;
	std::vector<int> pitches;
	NoteEvent(double s, double d, const std::vector<int>& p) : start(s), duration(d), pitches(p) {}
};

struct ChordSymbol {
    double start;
    std::vector<int> pitches;
    ChordSymbol(double s,const std::vector<int>& p):start(s),pitches(p){}
};

struct Score {
    std::vector<ChordSymbol> chordSymbols;
	std::vector<NoteEvent> events;
	double beats = 0, bpm = 120;
    std::vector<double> abcRepeatBeats;
	bool hasTempo = false, hasKey = false;
	std::array<bool,12> scale{};
    int keyTonic=-1;
    std::string keyLabel="---";
};

static int pitchOf(char c, int octave, int accidental) {
	int pc = 0;
	switch (std::toupper((unsigned char)c)) {
		case 'C': pc=0; break; case 'D': pc=2; break; case 'E': pc=4; break;
		case 'F': pc=5; break; case 'G': pc=7; break; case 'A': pc=9; break;
		case 'B': pc=11; break;
	}
	return (octave + 1) * 12 + pc + accidental;
}

static bool noteChar(char c) { return (c >= 'A' && c <= 'G') || (c >= 'a' && c <= 'g'); }

static double lengthAfter(const std::string& s, size_t& p) {
	size_t start = p;
	while (p < s.size() && std::isdigit((unsigned char)s[p])) ++p;
	double numerator = p > start ? std::atof(s.substr(start, p-start).c_str()) : 1.;
	if (p < s.size() && s[p] == '/') {
		++p;
		start = p;
		while (p < s.size() && std::isdigit((unsigned char)s[p])) ++p;
		double denominator = p > start ? std::atof(s.substr(start, p-start).c_str()) : 2.;
		if (denominator > 0) numerator /= denominator;
		else numerator = 1.;
	}
	return numerator;
}

static int parsePitch(const std::string& s, size_t& p, const std::array<int,7>& key,
                      std::array<int,7>& barAcc) {
	int accidental = 999;
	if (p < s.size() && (s[p] == '^' || s[p] == '_' || s[p] == '=')) {
		char a = s[p++]; accidental = a == '^' ? 1 : (a == '_' ? -1 : 0);
		if (p < s.size() && s[p] == a && a != '=') { accidental *= 2; ++p; }
	}
	if (p >= s.size() || !noteChar(s[p])) return -1;
	char c = s[p++];
	const std::string letters = "CDEFGAB";
	int ix = (int)letters.find((char)std::toupper((unsigned char)c));
	int octave = std::islower((unsigned char)c) ? 5 : 4;
	while (p < s.size() && (s[p] == ',' || s[p] == '\'')) {
		octave += s[p] == '\'' ? 1 : -1; ++p;
	}
	if (accidental != 999) barAcc[ix] = accidental;
	else accidental = barAcc[ix] != 999 ? barAcc[ix] : key[ix];
	return pitchOf(c, octave, accidental);
}

static std::array<int,7> keyAccidentals(std::string name) {
	std::array<int,7> result{};
	// Major and relative minor key signatures, up to seven accidentals.
	static const char* sharpKeys[] = {"G", "D", "A", "E", "B", "F#", "C#"};
	static const char* flatKeys[] = {"F", "Bb", "Eb", "Ab", "Db", "Gb", "Cb"};
	static const char* minorSharp[] = {"Em", "Bm", "F#m", "C#m", "G#m", "D#m", "A#m"};
	static const char* minorFlat[] = {"Dm", "Gm", "Cm", "Fm", "Bbm", "Ebm", "Abm"};
	int count = 0, sign = 0;
	for (int i=0; i<7; ++i) {
		if (name == sharpKeys[i] || name == minorSharp[i]) {count=i+1; sign=1; break;}
		if (name == flatKeys[i] || name == minorFlat[i]) {count=i+1; sign=-1; break;}
	}
	const int sharpOrder[] = {3,0,4,1,5,2,6}; // F C G D A E B
	const int flatOrder[] = {6,2,5,1,4,0,3};  // B E A D G C F
	for (int i=0; i<count; ++i) result[sign>0 ? sharpOrder[i] : flatOrder[i]] = sign;
	return result;
}

// Strict diatonic mode parser. Invalid keys leave quantization in passthrough.
static bool parseModalKey(std::string value, std::array<bool,12>& scale) {
    scale.fill(false);
    size_t comment=value.find('%'); if(comment!=std::string::npos) value.resize(comment);
    size_t i=0;
    while(i<value.size() && std::isspace((unsigned char)value[i])) ++i;
    if(i>=value.size()) return false;
    char note=(char)std::toupper((unsigned char)value[i++]);
    const std::string names="CDEFGAB";
    size_t index=names.find(note);
    if(index==std::string::npos) return false;
    static const int natural[]={0,2,4,5,7,9,11};
    int tonic=natural[index];
    if(i<value.size() && (value[i]=='#' || value[i]=='b' || value[i]=='B')) tonic+=value[i++]=='#'?1:-1;
    while(i<value.size() && std::isspace((unsigned char)value[i])) ++i;
    std::string mode;
    for(;i<value.size();++i) {
        unsigned char c=(unsigned char)value[i];
        if(std::isspace(c)) continue;
        if(!std::isalpha(c)) return false;
        mode+=(char)std::tolower(c);
    }
    int m=-1;
    if(mode.empty() || mode=="maj" || mode=="major" || mode=="ion" || mode=="ionian") m=0;
    else if(mode=="dor" || mode=="dorian") m=1;
    else if(mode=="phr" || mode=="phrygian") m=2;
    else if(mode=="lyd" || mode=="lydian") m=3;
    else if(mode=="mix" || mode=="mixolydian" || mode=="modal") m=4;
    else if(mode=="min" || mode=="minor" || mode=="m" || mode=="aeo" || mode=="aeolian") m=5;
    else if(mode=="loc" || mode=="locrian") m=6;
    if(m<0) return false;
    static const int steps[7][7]={{0,2,4,5,7,9,11},{0,2,3,5,7,9,10},
        {0,1,3,5,7,8,10},{0,2,4,6,7,9,11},{0,2,4,5,7,9,10},
        {0,2,3,5,7,8,10},{0,1,3,5,6,8,10}};
    for(int k=0;k<7;++k) scale[(tonic+steps[m][k]+24)%12]=true;
    return true;
}
// Parse the tonic and display mode independently of the existing scale parser.
static bool parseKeyDisplay(std::string value, int& tonic, std::string& label) {
    size_t comment=value.find('%'); if(comment!=std::string::npos) value.resize(comment);
    size_t i=0; while(i<value.size() && std::isspace((unsigned char)value[i])) ++i;
    if(i==value.size()) return false;
    char note=(char)std::toupper((unsigned char)value[i++]);
    const std::string names="CDEFGAB";
    size_t ix=names.find(note); if(ix==std::string::npos) return false;
    static const int pitches[]={0,2,4,5,7,9,11};
    tonic=pitches[ix]; label=std::string(1,note);
    if(i<value.size() && (value[i]=='#' || value[i]=='b' || value[i]=='B')) {
        char accidental=value[i++]; tonic+=(accidental=='#'?1:-1);
        label+=(accidental=='#'?"#":"b");
    }
    std::string mode;
    for(;i<value.size();++i) {
        unsigned char c=(unsigned char)value[i];
        if(std::isspace(c)) continue;
        if(!std::isalpha(c)) return false;
        mode+=(char)std::tolower(c);
    }
    const char* shortMode=nullptr;
    if(mode.empty() || mode=="maj" || mode=="major" || mode=="ion" || mode=="ionian") shortMode="MAJ";
    else if(mode=="m" || mode=="min" || mode=="minor" || mode=="aeo" || mode=="aeolian") shortMode="MIN";
    else if(mode=="dor" || mode=="dorian") shortMode="DOR";
    else if(mode=="phr" || mode=="phrygian") shortMode="PHR";
    else if(mode=="lyd" || mode=="lydian") shortMode="LYD";
    else if(mode=="mix" || mode=="mixolydian" || mode=="modal") shortMode="MIX";
    else if(mode=="loc" || mode=="locrian") shortMode="LOC";
    else return false;
    label+=" "; label+=shortMode;
    tonic=(tonic+12)%12;
    return true;
}
// Expand standard ABC repeat bars before note parsing. Each repeat is expanded
// exactly once; jumps mark where the second pass begins for EOC generation.
// Handles |: :|, :| without opener, ::, and [1 / [2 alternate endings.
static std::string expandABCRepeats(const std::string& body, std::vector<size_t>& jumps) {
    std::string out;
    size_t sectionStart=0;
    size_t firstEnding=std::string::npos;
    std::string firstPass;
    bool awaitingSecond=false;
    for(size_t i=0;i<body.size();) {
        if(i+1<body.size() && body.compare(i,2,"|:")==0) {
            sectionStart=out.size(); firstEnding=std::string::npos;
            i+=2; continue;
        }
        if(i+1<body.size() && body.compare(i,2,"[1")==0) {
            firstEnding=out.size(); i+=2; continue;
        }
        if(i+1<body.size() && body.compare(i,2,"[2")==0) {
            // A second ending belongs only to the second pass.
            i+=2; awaitingSecond=false; continue;
        }
        if(i+1<body.size() && (body.compare(i,2,":|")==0 || body.compare(i,2,"::")==0)) {
            bool doubleRepeat=body.compare(i,2,"::")==0;
            size_t end=out.size();
            size_t commonEnd=firstEnding==std::string::npos?end:firstEnding;
            std::string common=out.substr(sectionStart,commonEnd-sectionStart);
            std::string ending=firstEnding==std::string::npos?std::string():out.substr(firstEnding,end-firstEnding);
            // The first pass is already present in out. Append the second pass.
            if(!common.empty() || !ending.empty()) {
                jumps.push_back(out.size());
                out+=common;
                if(firstEnding==std::string::npos) out+=ending;
            }
            i+=2;
            // :|2 and |2 introduce the alternate second ending.
            if(i<body.size() && body[i]=='2') ++i;
            sectionStart=out.size(); firstEnding=std::string::npos;
            awaitingSecond=true;
            if(doubleRepeat) sectionStart=out.size();
            continue;
        }
        if(i+1<body.size() && body.compare(i,2,"|2")==0 && awaitingSecond) {
            i+=2; awaitingSecond=false; continue;
        }
        out+=body[i++];
    }
    return out;
}
// Chord-symbol support: a small, explicit subset of ABC quoted harmony labels.
// Root, accidentals, major/minor/diminished/augmented, sus2/sus4 and sevenths.
// Unrecognized quoted text remains an annotation and never creates notes.
static std::vector<int> pitchesForChordSymbol(const std::string& symbol) {
    if(symbol.empty()) return {};
    const std::string letters="CDEFGAB";
    char root=(char)std::toupper((unsigned char)symbol[0]);
    size_t idx=letters.find(root);
    if(idx==std::string::npos) return {};
    static const int roots[]={0,2,4,5,7,9,11};
    int pc=roots[idx];
    size_t p=1;
    if(p<symbol.size() && (symbol[p]=='#'||symbol[p]=='b')) pc+=(symbol[p++]=='#'?1:-1);
    std::string suffix=symbol.substr(p);
    std::transform(suffix.begin(),suffix.end(),suffix.begin(),[](unsigned char c){return (char)std::tolower(c);});
    // Reject quoted words such as "Fine" rather than treating them as chords.
    bool minor=false,dim=false,aug=false,sus2=false,sus4=false,major7=false,seventh=false;
    if(suffix==""||suffix=="maj"||suffix=="major") {}
    else if(suffix=="m"||suffix=="min"||suffix=="minor") minor=true;
    else if(suffix=="dim"||suffix=="o") dim=true;
    else if(suffix=="aug"||suffix=="+") aug=true;
    else if(suffix=="sus"||suffix=="sus4") sus4=true;
    else if(suffix=="sus2") sus2=true;
    else if(suffix=="7") seventh=true;
    else if(suffix=="m7"||suffix=="min7") {minor=true;seventh=true;}
    else if(suffix=="maj7"||suffix=="ma7") {major7=true;}
    else if(suffix=="dim7") {dim=true;seventh=true;}
    else if(suffix=="m7b5") {dim=true;seventh=true;}
    else if(suffix=="6"||suffix=="m6") {minor=suffix=="m6";}
    else return {};
    int third=sus2?2:sus4?5:(minor||dim?3:4);
    int fifth=dim?6:aug?8:7;
    int base=48+((pc+12)%12); // C3=48, a comfortable accompaniment register
    std::vector<int> notes={base,base+third,base+fifth};
    if(seventh) notes.push_back(base+(dim && suffix=="dim7"?9:10));
    else if(major7) notes.push_back(base+11);
    else if(suffix=="6"||suffix=="m6") notes.push_back(base+9);
    return notes;
}

static std::shared_ptr<const Score> parseABC(const std::string& text) {
	auto score = std::make_shared<Score>();
	double unit = .5; // ABC default, updated from M: unless L: is explicit
    bool explicitLength = false;
    double meterNumerator = 4., meterDenominator = 4.;
	std::array<int,7> key{};
	std::array<int,7> barAcc;
	barAcc.fill(999);
	std::string body;
	size_t pos=0;
	while (pos < text.size()) {
		size_t end = text.find('\n', pos);
		if (end == std::string::npos) end = text.size();
		std::string line = text.substr(pos, end-pos);
		if (line.size() >= 2 && std::isalpha((unsigned char)line[0]) && line[1] == ':') {
			std::string value = line.substr(2);
			while (!value.empty() && std::isspace((unsigned char)value[0])) value.erase(0,1);
			while (!value.empty() && std::isspace((unsigned char)value.back())) value.pop_back();
			if (line[0] == 'M') {
                size_t slash=value.find('/');
                if (slash!=std::string::npos) {
                    double a=std::atof(value.substr(0,slash).c_str());
                    double b=std::atof(value.substr(slash+1).c_str());
                    if(a>0 && b>0) {meterNumerator=a;meterDenominator=b;}
                } else if(value=="C") {meterNumerator=4;meterDenominator=4;}
                else if(value=="C|") {meterNumerator=2;meterDenominator=2;}
                if(!explicitLength) unit=(meterNumerator/meterDenominator)<.75 ? .25 : .5;
            } else if (line[0] == 'L') {
				size_t slash = value.find('/');
				if (slash != std::string::npos) {
					double a=std::atof(value.substr(0,slash).c_str());
					double b=std::atof(value.substr(slash+1).c_str());
					if (a>0 && b>0) {unit=4*a/b; explicitLength=true;}
				}
			} else if (line[0] == 'Q') {
				size_t eq=value.find('=');
				double bpm=std::atof(value.substr(eq == std::string::npos ? 0 : eq+1).c_str());
				if (bpm >= 10 && bpm <= 500) {
					double multiplier=1.;
					if (eq != std::string::npos) {
						std::string beat=value.substr(0,eq);
						size_t slash=beat.find('/');
						if (slash != std::string::npos) {
							double a=std::atof(beat.substr(0,slash).c_str());
							double b=std::atof(beat.substr(slash+1).c_str());
							if (a>0 && b>0) multiplier=4*a/b;
						}
					}
					score->bpm = std::max(10., std::min(500., bpm*multiplier));
				score->hasTempo = true;
				}
			} else if (line[0] == 'K') {
                  score->hasKey=parseModalKey(value,score->scale);
                  int tonic=-1; std::string keyName="---";
                  if(score->hasKey && parseKeyDisplay(value,tonic,keyName)) {
                      score->keyTonic=tonic; score->keyLabel=keyName;
                  } else { score->keyTonic=-1; score->keyLabel="---"; }
                  // Preserve existing ABC note spelling/key signature behavior.
                  key=keyAccidentals(value);
            }
		} else {
			size_t comment=line.find('%');
			body += line.substr(0,comment); body += ' ';
		}
		pos = end + 1;
	}
	std::vector<size_t> repeatPositions;
    body=expandABCRepeats(body,repeatPositions);
    double cursor=0, triplet=1.; int tripletLeft=0;
	for (size_t i=0; i<body.size();) {
        char c=body[i];
        // Quoted ABC chord symbols are annotations, not notes or time events.
        if(c=='"') {
            size_t close=body.find('"',i+1);
            if(close==std::string::npos) {++i;continue;}
            auto chord=pitchesForChordSymbol(body.substr(i+1,close-i-1));
            if(!chord.empty()) score->chordSymbols.push_back(ChordSymbol{cursor,chord});
            i=close+1;
            continue;
        }
        if(std::find(repeatPositions.begin(),repeatPositions.end(),i)!=repeatPositions.end())
            score->abcRepeatBeats.push_back(cursor);
		if (c == '|') { barAcc.fill(999); ++i; continue; }
		if (c == '(' && i+1<body.size() && body[i+1]=='3') {
			tripletLeft=3; triplet=2./3.; i+=2; continue;
		}
		if (c == '[' && i+1<body.size() && (std::isdigit((unsigned char)body[i+1]) || body[i+1]=='|')) {
			++i; continue;
		}
		if (c == '[') {
			++i; std::vector<int> chord;
			while (i<body.size() && body[i]!=']') {
				size_t old=i;
				int n=parsePitch(body,i,key,barAcc);
				if (n>=0) { if (chord.size()<16) chord.push_back(n); lengthAfter(body,i); }
				else i=old+1;
			}
			if (i<body.size()) ++i;
			double dur=unit*lengthAfter(body,i)*(tripletLeft>0 ? triplet : 1.);
			if (!chord.empty()) score->events.push_back(NoteEvent{cursor,dur,chord});
			cursor+=dur;
			if (tripletLeft>0) --tripletLeft;
			continue;
		}
		if (c=='z' || c=='x' || noteChar(c) || c=='^' || c=='_' || c=='=') {
			bool rest=(c=='z'||c=='x');
			int pitch=-1;
			if (rest) ++i;
			else {
				size_t old=i; pitch=parsePitch(body,i,key,barAcc);
				if (pitch<0) {i=old+1; continue;}
			}
			double dur=unit*lengthAfter(body,i)*(tripletLeft>0 ? triplet : 1.);
			if (!rest) score->events.push_back(NoteEvent{cursor,dur,{pitch}});
			cursor+=dur;
			if (tripletLeft>0) --tripletLeft;
			continue;
		}
		++i;
	}
	score->beats=cursor;
	return score;
}

// Split ABC voice streams without changing the established single-timeline parser.
// V: declaration order determines output numbers, not lexicographic order of voice IDs.
static std::array<std::shared_ptr<const Score>,16> parseVoiceScores(const std::string& text) {
    std::array<std::shared_ptr<const Score>,16> result{};
    std::vector<std::string> ids;
    std::array<std::string,16> bodies{};
    std::string headers;
    int current=-1;
    auto selectVoice=[&](const std::string& token)->int {
        size_t p=token.find_first_not_of(" \t");
        if(p==std::string::npos) return -1;
        size_t end=token.find_first_of(" \t\r\n]",p);
        std::string id=token.substr(p,end==std::string::npos?std::string::npos:end-p);
        for(size_t i=0;i<ids.size();++i) if(ids[i]==id) return (int)i;
        if(ids.size()>=16) return -1;
        ids.push_back(id); return (int)ids.size()-1;
    };
    size_t pos=0;
    while(pos<text.size()) {
        size_t end=text.find('\n',pos);
        if(end==std::string::npos) end=text.size();
        std::string line=text.substr(pos,end-pos);
        if(line.size()>1 && line[0]=='V' && line[1]==':') {
            current=selectVoice(line.substr(2));
        } else if(line.size()>1 && std::isalpha((unsigned char)line[0]) && line[1]==':') {
            if(line[0]=='K'||line[0]=='L'||line[0]=='M'||line[0]=='Q') headers+=line+"\n";
        } else if(line.rfind("%%",0)!=0 && line.rfind("w:",0)!=0 && line.rfind("W:",0)!=0) {
            size_t i=0;
            while(i<line.size()) {
                if(line.compare(i,3,"[V:")==0) {
                    size_t close=line.find(']',i+3);
                    if(close!=std::string::npos) {current=selectVoice(line.substr(i+3,close-i-3));i=close+1;continue;}
                }
                if(current>=0) bodies[current]+=line[i];
                ++i;
            }
            if(current>=0) bodies[current]+='\n';
        }
        pos=end+1;
    }
    if(ids.empty()) {result[0]=parseABC(text);return result;}
    for(size_t i=0;i<ids.size();++i) result[i]=parseABC(headers+bodies[i]);
    return result;
}

// --- Text helpers for pasted ABC ---------------------------------------------------------------

// Clipboard text from Windows uses \r\n; the parser expects plain \n.
static std::string normalizeText(const std::string& s) {
	std::string out;
	out.reserve(s.size());
	for (size_t i=0; i<s.size(); ++i) {
		if (s[i] == '\r') {
			if (i+1 < s.size() && s[i+1] == '\n') continue;   // \r\n -> \n
			out += '\n';                                       // lone \r -> \n
		}
		else out += s[i];
	}
	if (out.size() > 65536) out.resize(65536);                 // sanity limit
	return out;
}

static std::string trimmed(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b-a+1);
}

// Returns the text of the first "T:" line, "Untitled" if there is none, or "" if the tune is empty.
static std::string extractTitle(const std::string& text) {
	if (trimmed(text).empty()) return "";
	size_t pos = 0;
	while (pos < text.size()) {
		size_t end = text.find('\n', pos);
		if (end == std::string::npos) end = text.size();
		std::string line = trimmed(text.substr(pos, end-pos));
		if (line.size() >= 2 && line[0] == 'T' && line[1] == ':') {
			std::string t = trimmed(line.substr(2));
			if (!t.empty()) return t;
		}
		pos = end + 1;
	}
	return "Untitled";
}

struct ABCSequencer : Module {
	enum ParamId { PLAY_PARAM, STOP_PARAM, RESET_PARAM, NEXT_PARAM, PREV_PARAM,
		REPEAT_PARAM, REPEAT_COUNT_PARAM, ADVANCE_PARAM, PARAMS_LEN };
	enum InputId { CLOCK_INPUT, PLAY_INPUT, STOP_INPUT, RESET_INPUT,
		NEXT_INPUT, PREV_INPUT, QUANT_INPUT, INPUTS_LEN };
	enum OutputId { PITCH_OUTPUT, GATE_OUTPUT, EOC_OUTPUT, CLOCK_OUTPUT, QUANT_OUTPUT, KEY_OUTPUT, CHORD_PITCH_OUTPUT, CHORD_GATE_OUTPUT, OUTPUTS_LEN };
	enum LightId { PLAY_LIGHT, RESET_LIGHT, STOP_LIGHT, LIGHTS_LEN };

	std::string songs[SONG_COUNT];
	std::string titles[SONG_COUNT];                 // display titles, set by updateSong()
	std::shared_ptr<const Score> scores[SONG_COUNT];
    std::array<std::shared_ptr<const Score>,16> voiceScores[SONG_COUNT];
	int selectedSong = 0;                           // the tune that copy/paste acts on (UI only)
	bool darkPanel = true;                          // panel theme, saved with the patch
	std::atomic<int> playingSong{0};                // the tune the sequencer will play / is playing
	std::atomic<int> cueRequest{-1};
	std::atomic<int> playTuneRequest{-1}; // LCD double-click transport request                // set by the LCD, applied in process()
	std::atomic<bool> activeDisplay{false};         // running or waiting for clock (for the LCD marker)

	dsp::SchmittTrigger playButton, stopButton, resetButton, nextButton, prevButton;
	dsp::SchmittTrigger playCV, stopCV, resetCV, nextCV, prevCV, clockTrigger;
	dsp::PulseGenerator eocPulse;
    std::atomic<int> eocMode{0}; // 0 plugin repeat, 1 ABC repeat, 2 tune change
    size_t nextABCRepeat=0;
	bool running=false, pendingStart=false;
	double beat=0, clockTime=0, clockPeriod=.5;
	int clockPulses=0, completed=0;
	float resetFlash=0.f;
    bool stopAtEndOfList=false;
    std::atomic<bool> stoppedAtListEnd{false};
    int listStartSong=0; // first tune of the current playback run
    bool previousExternalClock=false;
    int externalPPQN=1; // default for new modules; saved patches retain 4/24
    std::atomic<int> keyOutputOctave{0}; // tonic output octave, default 0
    float fallbackBPM=120.f;
    double clockPhase=0.;
    dsp::PulseGenerator clockPulse;

	ABCSequencer() {
		config(PARAMS_LEN, INPUTS_LEN, OUTPUTS_LEN, LIGHTS_LEN);
		configButton(PLAY_PARAM,"Play"); configButton(STOP_PARAM,"Stop");
		configButton(RESET_PARAM,"Reset"); configButton(NEXT_PARAM,"Next tune");
		configButton(PREV_PARAM,"Previous tune");
		configSwitch(REPEAT_PARAM,0,1,0,"Repeats",{"Off","On"});
		configSwitch(REPEAT_COUNT_PARAM,0,3,0,"Repeat count",{"2","3","4","Infinite"});
		configSwitch(ADVANCE_PARAM,0,1,0,"Continue to next tune",{"Off","On"});
		configInput(CLOCK_INPUT,"External clock (1, 4 or 24 PPQN)");
        configInput(QUANT_INPUT,"Polyphonic quantizer V/oct");
		configInput(PLAY_INPUT,"Play trigger"); configInput(STOP_INPUT,"Stop trigger");
		configInput(RESET_INPUT,"Reset trigger"); configInput(NEXT_INPUT,"Next tune trigger");
		configInput(PREV_INPUT,"Previous tune trigger");
		configOutput(PITCH_OUTPUT,"Polyphonic pitch (V/oct)");
		configOutput(GATE_OUTPUT,"Polyphonic gate"); configOutput(EOC_OUTPUT,"End of cycle trigger");
        configOutput(CLOCK_OUTPUT,"Clock: external passthrough or internal 4 PPQN");
        configOutput(QUANT_OUTPUT,"Key-quantized polyphonic V/oct");
        configOutput(KEY_OUTPUT,"Key tonic (selectable octave, V/oct)");
        configOutput(CHORD_PITCH_OUTPUT,"Quoted chord symbol V/oct (polyphonic)");
        configOutput(CHORD_GATE_OUTPUT,"Quoted chord symbol gate (polyphonic)");
		for (int i=0;i<SONG_COUNT;i++) {
            scores[i]=parseABC("");
            voiceScores[i][0]=scores[i];
        }
	}

	void updateSong(int i, const std::string& s) {
		if (i<0 || i>=SONG_COUNT) return;
		songs[i]=normalizeText(s);
		titles[i]=extractTitle(songs[i]);
		auto voices=parseVoiceScores(songs[i]);
        // For multivoice ABC the primary module follows voice 1, not a concatenation of all parts.
        std::atomic_store(&scores[i],voices[0] ? voices[0] : parseABC(songs[i]));
        for(int v=0;v<16;++v) std::atomic_store(&voiceScores[i][v],voices[v]);
	}

	// Called from the UI thread (menu / Ctrl+V on the LCD).
	void pasteFromClipboard(int i) {
		if (i<0 || i>=SONG_COUNT) return;
		const char* clip = glfwGetClipboardString(APP->window->win);
		if (!clip || !*clip) return;
		updateSong(i, clip);
	}

	void copyToClipboard(int i) {
		if (i<0 || i>=SONG_COUNT) return;
		glfwSetClipboardString(APP->window->win, songs[i].c_str());
	}

	// Next (dir = 1) or previous (dir = -1) tune that actually contains notes.
	int nextFilled(int from, int dir) {
		for (int k=1; k<=SONG_COUNT; k++) {
			int idx=((from+dir*k)%SONG_COUNT+SONG_COUNT)%SONG_COUNT;
			auto s=std::atomic_load(&scores[idx]);
			if (s && s->beats>0) return idx;
		}
		return from;
	}

	json_t* dataToJson() override {
		json_t* root=json_object(), *arr=json_array();
		for (const auto& song:songs) json_array_append_new(arr,json_string(song.c_str()));
		json_object_set_new(root,"songs",arr);
		json_object_set_new(root,"selectedSong",json_integer(selectedSong));
		json_object_set_new(root,"darkPanel",json_boolean(darkPanel));
        json_object_set_new(root,"eocMode",json_integer(eocMode.load()));
        json_object_set_new(root,"stopAtEndOfList",json_boolean(stopAtEndOfList));
        json_object_set_new(root,"externalPPQN",json_integer(externalPPQN));
        json_object_set_new(root,"keyOutputOctave",json_integer(keyOutputOctave.load()));
        json_object_set_new(root,"fallbackBPM",json_real(fallbackBPM));
		return root;
	}

	void dataFromJson(json_t* root) override {
		json_t* arr=json_object_get(root,"songs");
		if (json_is_array(arr)) {
			size_t n=std::min<size_t>(json_array_size(arr),(size_t)SONG_COUNT);   // old 3-song patches still load
			for (size_t i=0;i<n;i++) {
				json_t* v=json_array_get(arr,i);
				if (json_is_string(v)) updateSong((int)i,json_string_value(v));
			}
		}
		json_t* v=json_object_get(root,"selectedSong");
		if (json_is_integer(v)) selectedSong=std::max(0,std::min(SONG_COUNT-1,(int)json_integer_value(v)));
		json_t* mode=json_object_get(root,"eocMode");
        if(json_is_integer(mode)) eocMode.store(std::max(0,std::min(2,(int)json_integer_value(mode))));
        json_t* dark=json_object_get(root,"darkPanel");
		if (dark) darkPanel=json_is_true(dark);
		json_t* endMode=json_object_get(root,"stopAtEndOfList");
        if (endMode) stopAtEndOfList=json_is_true(endMode);
        json_t* ppqn=json_object_get(root,"externalPPQN");
        if (json_is_integer(ppqn)) externalPPQN=(json_integer_value(ppqn)==24 || json_integer_value(ppqn)==4)?(int)json_integer_value(ppqn):1;
        json_t* oct=json_object_get(root,"keyOutputOctave");
        if (json_is_integer(oct)) keyOutputOctave.store(std::max(-4,std::min(4,(int)json_integer_value(oct))));
        json_t* bpm=json_object_get(root,"fallbackBPM");
        if (json_is_number(bpm)) fallbackBPM=std::max(20.f,std::min(300.f,(float)json_number_value(bpm)));
        playingSong=selectedSong;
        listStartSong=selectedSong;
	}

    // Expander event lookup cache, owned by each sequencer instance.
    const Score* voiceCacheScore[16] = {};
    int voiceCacheIndex[16] = {};
    double voiceCacheBeat[16] = {};
    bool voiceCacheValid[16] = {};
	void process(const ProcessArgs& args) override {
		bool playBtn=playButton.process(params[PLAY_PARAM].getValue());
        bool playTrig=playCV.process(inputs[PLAY_INPUT].getVoltage());
        bool play=playBtn || playTrig;
		bool stopBtn=stopButton.process(params[STOP_PARAM].getValue());
        bool stopTrig=stopCV.process(inputs[STOP_INPUT].getVoltage());
        bool stop=stopBtn || stopTrig;
		bool resetBtn=resetButton.process(params[RESET_PARAM].getValue());
        bool resetTrig=resetCV.process(inputs[RESET_INPUT].getVoltage());
        bool reset=resetBtn || resetTrig;
		bool nextBtn=nextButton.process(params[NEXT_PARAM].getValue());
        bool nextTrig=nextCV.process(inputs[NEXT_INPUT].getVoltage());
        bool next=nextBtn || nextTrig;
		bool prevBtn=prevButton.process(params[PREV_PARAM].getValue());
        bool prevTrig=prevCV.process(inputs[PREV_INPUT].getVoltage());
        bool prev=prevBtn || prevTrig;
		bool external=inputs[CLOCK_INPUT].isConnected();
        static_assert(SONG_COUNT == 4, "Unexpected song count");
        if (external != previousExternalClock) {
            clockPulses=0;
            clockTime=0.;
            clockPeriod=.5 / externalPPQN;
            clockTrigger.reset();
            previousExternalClock=external;
            if (running && external) {running=false; pendingStart=true;}
            else if (pendingStart && !external) {pendingStart=false; running=true;}
        }
		clockTime+=args.sampleTime;
		bool tick=external && clockTrigger.process(inputs[CLOCK_INPUT].getVoltage());
		if (external && tick) {
			if (clockPulses>0 && clockTime>.0005 && clockTime<10.) clockPeriod=clockTime;
			clockTime=0.; ++clockPulses;
		}
		int tuneAtStart=playingSong.load();
        bool automaticTuneChange=false;
        if (stop) {
            running=false; pendingStart=false; clockPhase=0.;
            beat=0.; completed=0; nextABCRepeat=0;
            playingSong=listStartSong;
            stoppedAtListEnd.store(true); // show the actual restart tune while stopped
        }
		if (reset) {beat=0; completed=0; running=false; pendingStart=false; resetFlash=.12f; clockPhase=0.;}

		// A click on the LCD cues that tune, but never interrupts playback.
		int cue=cueRequest.exchange(-1);
		if (cue>=0 && cue<SONG_COUNT && !running) {playingSong=cue; beat=0; completed=0; stoppedAtListEnd.store(false);}
        int requestedTune=playTuneRequest.exchange(-1);
        if (requestedTune>=0 && requestedTune<SONG_COUNT) {
            auto requestedScore=std::atomic_load(&scores[requestedTune]);
            if (requestedScore && requestedScore->beats>0) {
                playingSong=requestedTune;
                stoppedAtListEnd.store(false);
                listStartSong=requestedTune;
                beat=0; completed=0; clockPhase=0.; nextABCRepeat=0;
                running=!external; pendingStart=external;
                if (!external) clockPulse.trigger(.001f);
            }
        }

		int ps=playingSong.load();
		if (next || prev) {
            stoppedAtListEnd.store(false);
			ps=nextFilled(ps,next?1:-1);
            nextABCRepeat=0;
			playingSong=ps;
			beat=0; completed=0;
			if (external && running) {running=false; pendingStart=true;}
		}
		if (play) {
            stoppedAtListEnd.store(false);
            listStartSong=playingSong.load();
            nextABCRepeat=0;
			beat=0; completed=0;
			running=!external; pendingStart=external; clockPhase=0.;
            if (!external) clockPulse.trigger(.001f);
		}
		if (external && tick && pendingStart) {
			pendingStart=false; running=true; beat=0;
		}
        ps=playingSong.load();
		auto score=std::atomic_load(&scores[ps]);
        const double outputBeat=beat;
        const bool outputRunning=running && score && score->beats>0;
		if (running && score && score->beats>0) {
			double period=external ? clockPeriod*externalPPQN : 60./(score->hasTempo ? score->bpm : fallbackBPM);
			if (period<.001) period=.5;
			// Detect current event before advancing, to play the first note immediately.
			std::array<float,16> volts{};
			std::array<float,16> gates{};
			int channels=0;
			for (const auto& ev:score->events) {
				if (beat >= ev.start && beat < ev.start+ev.duration) {
					bool gateOn=(beat-ev.start)<ev.duration*.9;
					for (int midi:ev.pitches) {
						if (channels>=16) break;
						volts[channels]=(midi-60)/12.f;
						gates[channels]=gateOn ? 10.f : 0.f;
						++channels;
					}
				}
			}
			outputs[PITCH_OUTPUT].setChannels(std::max(1,channels));
			outputs[GATE_OUTPUT].setChannels(std::max(1,channels));
			for (int i=0;i<std::max(1,channels);i++) {
				outputs[PITCH_OUTPUT].setVoltage(volts[i],i);
				outputs[GATE_OUTPUT].setVoltage(gates[i],i);
			}
			beat+=args.sampleTime/period;
            if(eocMode.load()==1) {
                while(nextABCRepeat<score->abcRepeatBeats.size() &&
                      beat>=score->abcRepeatBeats[nextABCRepeat]) {
                    eocPulse.trigger(.01f); ++nextABCRepeat;
                }
            }
			if (beat>=score->beats) {
				++completed; beat=0; nextABCRepeat=0;
				bool repeat=params[REPEAT_PARAM].getValue()>.5f;
				int choice=(int)std::round(params[REPEAT_COUNT_PARAM].getValue());
				bool again=repeat && (choice==3 || completed<choice+2);
				if (again && eocMode.load()==0) eocPulse.trigger(.01f);
                if (!again) {
					completed=0;
					if (params[ADVANCE_PARAM].getValue()>.5f) {
                        int destination=nextFilled(ps,1);
                        if (stopAtEndOfList && destination<=ps) {
                            running=false;
                            pendingStart=false;
                            beat=0;
                            // Return transport to the tune highlighted when stopped.
                            // The LCD uses selectedSong while stopped.
                            playingSong=ps;
                            stoppedAtListEnd.store(true);
                        } else {
                            playingSong=destination;
                            automaticTuneChange=(destination!=ps);
                        }
                    }
                    else running=false;
				}
			}
		} else {
			outputs[PITCH_OUTPUT].setChannels(1);
			outputs[GATE_OUTPUT].setChannels(1);
			outputs[PITCH_OUTPUT].setVoltage(0);
			outputs[GATE_OUTPUT].setVoltage(0);
			if (running) running=false;   // the selected tune is empty: nothing to play
		}
        if(playingSong.load()!=tuneAtStart) {
            nextABCRepeat=0;
            if(automaticTuneChange && eocMode.load()==2) eocPulse.trigger(.01f);
        }
        // Expander optimization v1: one atomic score load per voice and
        // logarithmic event/chord lookup. No transport or parser changes.
        if(rightExpander.module && (rightExpander.module->model==modelABCVoice16 || rightExpander.module->model==modelABCVoice8)) {
            auto* frame=(ABCVoiceFrame*)rightExpander.module->leftExpander.producerMessage;
            if(frame) {
                *frame=ABCVoiceFrame{};
                frame->running=outputRunning;
                int song=playingSong.load();
                std::shared_ptr<const Score> chordPart;
                for(int v=0;v<16;++v) {
                    auto part=std::atomic_load(&voiceScores[song][v]);
                    if(!part) {voiceCacheValid[v]=false;continue;}
                    frame->present[v]=!part->events.empty();
                    if(v==15) frame->finalVoiceReserved=true;
                    if(!chordPart && !part->chordSymbols.empty()) chordPart=part;
                    if(!outputRunning || part->beats<=0 || part->events.empty()) {
                        voiceCacheValid[v]=false;
                        continue;
                    }
                    // Parsed note events are sequential and ordered by start time.
                    const auto& events=part->events;
                    // Reuse the active event index until the next event starts.
                    // Re-search after backward transport, tune/score change, or reset.
                    int idx=-1;
                    if(voiceCacheValid[v] && voiceCacheScore[v]==part.get() &&
                       outputBeat>=voiceCacheBeat[v] &&
                       (voiceCacheIndex[v]+1>=(int)events.size() ||
                        outputBeat<events[voiceCacheIndex[v]+1].start)) {
                        idx=voiceCacheIndex[v];
                    } else {
                        auto found=std::upper_bound(events.begin(),events.end(),outputBeat,
                            [](double t,const NoteEvent& ev){return t<ev.start;});
                        idx=(int)(found-events.begin())-1;
                    }
                    voiceCacheScore[v]=part.get();
                    voiceCacheIndex[v]=idx;
                    voiceCacheBeat[v]=outputBeat;
                    voiceCacheValid[v]=true;
                    if(idx<0) continue;
                    auto it=events.begin()+idx;
                    if(outputBeat>=it->start && outputBeat<it->start+it->duration) {
                        const float gate=(outputBeat-it->start)<it->duration*.9 ? 10.f : 0.f;
                        int n=std::min(16,(int)it->pitches.size());
                        frame->channels[v]=n;
                        for(int c=0;c<n;++c) {
                            frame->pitch[v][c]=(it->pitches[c]-60)/12.f;
                            frame->gate[v][c]=gate;
                        }
                    }
                }
                if(chordPart) {
                    frame->chordPresent=true;
                    frame->chordPlaybackBeat=outputBeat;
                    if(outputRunning) {
                        const auto& marks=chordPart->chordSymbols;
                        auto it=std::upper_bound(marks.begin(),marks.end(),outputBeat,
                            [](double t,const ChordSymbol& mark){return t<mark.start;});
                        if(it!=marks.begin()) {
                            --it;
                            frame->chordEventIndex=(int)(it-marks.begin());
                            int n=std::min(16,(int)it->pitches.size());
                            frame->chordChannels=n;
                            for(int c=0;c<n;++c) {
                                frame->chordPitch[c]=(it->pitches[c]-60)/12.f;
                                frame->chordGate[c]=10.f;
                            }
                        }
                    }
                }
                rightExpander.module->leftExpander.messageFlipRequested=true;
            }
        }
        // Independent quoted-chord outputs. Bracketed ABC chords remain on the main voice.
        // The same parsed chord-symbol notes are used by the expanders.
        {
            std::shared_ptr<const Score> harmony;
            int currentSong=playingSong.load();
            for(int v=0;v<16;++v) {
                auto part=std::atomic_load(&voiceScores[currentSong][v]);
                if(part && !part->chordSymbols.empty()) {harmony=part;break;}
            }
            int n=0;
            const ChordSymbol* activeChord=nullptr;
            if(outputRunning && harmony) {
                const auto& marks=harmony->chordSymbols;
                auto it=std::upper_bound(marks.begin(),marks.end(),outputBeat,
                    [](double t,const ChordSymbol& mark){return t<mark.start;});
                if(it!=marks.begin()) {--it;activeChord=&*it;n=std::min(16,(int)it->pitches.size());}
            }
            outputs[CHORD_PITCH_OUTPUT].setChannels(std::max(1,n));
            outputs[CHORD_GATE_OUTPUT].setChannels(std::max(1,n));
            for(int c=0;c<std::max(1,n);++c) {
                outputs[CHORD_PITCH_OUTPUT].setVoltage(activeChord && c<n ? (activeChord->pitches[c]-60)/12.f : 0.f,c);
                outputs[CHORD_GATE_OUTPUT].setVoltage(activeChord && c<n ? 10.f : 0.f,c);
            }
        }
        // Independent polyphonic quantizer. No K: means exact passthrough.
        auto keyScore=std::atomic_load(&scores[playingSong.load()]);
        // C4 is 0 V, so tonic at octave 0 is (MIDI 12 + tonic - 60)/12.
        outputs[KEY_OUTPUT].setVoltage((keyScore && keyScore->keyTonic>=0) ?
            (keyScore->keyTonic-48)/12.f + (float)keyOutputOctave.load() : 0.f);
        int qc=inputs[QUANT_INPUT].isConnected()?inputs[QUANT_INPUT].getChannels():0;
        outputs[QUANT_OUTPUT].setChannels(std::max(1,qc));
        for(int ch=0;ch<std::max(1,qc);ch++) {
            float v=qc?inputs[QUANT_INPUT].getVoltage(ch):0.f;
            if(qc && keyScore && keyScore->hasKey) {
                int nearest=0; float distance=1e9f;
                int semitone=(int)std::round(v*12.f);
                for(int k=semitone-12;k<=semitone+12;k++) {
                    if(!keyScore->scale[((k%12)+12)%12]) continue;
                    float d=std::abs(v*12.f-k);
                    if(d<distance) {distance=d; nearest=k;}
                }
                if(distance<1e8f) v=nearest/12.f;
            }
            outputs[QUANT_OUTPUT].setVoltage(v,ch);
        }
        // Internal clock: 4 PPQN, 10V 1ms pulses, silent with external clock.
        bool clockEnabled=running && !external && score && score->beats>0;
        if(clockEnabled) {
            double bpm=score->hasTempo?score->bpm:fallbackBPM;
            clockPhase+=args.sampleTime*bpm*4./60.;
            if(clockPhase>=1.) {clockPhase-=std::floor(clockPhase); clockPulse.trigger(.001f);}
        } else clockPhase=0.;
        if(external) {
            // Transparent voltage passthrough, including while stopped.
            outputs[CLOCK_OUTPUT].setVoltage(inputs[CLOCK_INPUT].getVoltage());
            clockPulse.process(args.sampleTime);
        } else {
            outputs[CLOCK_OUTPUT].setVoltage((clockEnabled && clockPulse.process(args.sampleTime))?10.f:0.f);
        }
		outputs[EOC_OUTPUT].setVoltage(eocPulse.process(args.sampleTime)?10.f:0.f);

		// Status LEDs
		bool active=running || pendingStart;
		activeDisplay.store(active);
		lights[PLAY_LIGHT].setBrightness(active ? 1.f : 0.f);
		lights[STOP_LIGHT].setBrightness(active ? 0.f : 1.f);
		if (resetFlash>0.f) resetFlash-=args.sampleTime;
		lights[RESET_LIGHT].setBrightness(resetFlash>0.f ? 1.f : 0.f);
	}
};

// --- Display helpers -----------------------------------------------------------------------------

static void popLastUtf8Char(std::string& t) {
	while (!t.empty()) {
		unsigned char c = t.back();
		t.pop_back();
		if ((c & 0xC0) != 0x80) break;   // stop after removing a lead (or ASCII) byte
	}
}

static std::string upperAscii(std::string s) {
	for (auto& ch : s) if ((unsigned char)ch < 0x80) ch = (char)std::toupper((unsigned char)ch);
	return s;
}

// Shortens text with "..." so it fits in maxWidth. The font must already be set on vg.
static std::string fitText(NVGcontext* vg, const std::string& s, float maxWidth) {
	float b[4];
	nvgTextBounds(vg, 0.f, 0.f, s.c_str(), NULL, b);
	if (b[2] - b[0] <= maxWidth) return s;
	std::string t = s;
	while (!t.empty()) {
		popLastUtf8Char(t);
		std::string c = t + "...";
		nvgTextBounds(vg, 0.f, 0.f, c.c_str(), NULL, b);
		if (b[2] - b[0] <= maxWidth) return c;
	}
	return "";
}

// --- The LCD: four rows, one title per tune -------------------------------------------------------
struct TuneDisplay : widget::Widget {
	ABCSequencer* module = nullptr;
    double lastClickTime=-1.;
    int lastClickRow=-1;

	int rowAt(float y) {
		int r = (int)(y / (box.size.y / SONG_COUNT));
		return std::max(0, std::min(SONG_COUNT - 1, r));
	}

	void draw(const DrawArgs& args) override {
		std::shared_ptr<window::Font> font = APP->window->uiFont;
		if (!font) return;

		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, 3.f);
		nvgFillColor(args.vg, nvgRGB(0, 0, 0));
		nvgFill(args.vg);

		float rowH = box.size.y / SONG_COUNT;
		nvgFontSize(args.vg, 12.5f);
		nvgFontFaceId(args.vg, font->handle);
		nvgTextAlign(args.vg, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE);

		int playing = module ? module->playingSong.load() : 0;
		bool active = module ? module->activeDisplay.load() : false;
		int selected = module ? module->selectedSong : 0;

		for (int i = 0; i < SONG_COUNT; i++) {
			float y = i * rowH;
			bool isSel = (i == selected);
			bool isHighlighted = (i == ((active || (module && module->stoppedAtListEnd.load())) ? playing : selected));

			if (isHighlighted) {   // highlight the playing tune while active
				nvgBeginPath(args.vg);
				nvgRect(args.vg, 2.f, y + 1.f, box.size.x - 4.f, rowH - 2.f);
				nvgFillColor(args.vg, nvgRGB(230, 232, 238));
				nvgFill(args.vg);
			}

			// Title
			std::string title;
			bool empty = false;
			if (module) {
				empty = module->titles[i].empty();
				title = empty ? "- EMPTY -" : upperAscii(module->titles[i]);
			} else {
				title = "TUNE " + std::to_string(i + 1);   // module browser preview
			}
			title = fitText(args.vg, title, box.size.x - (isSel ? 91.f : 34.f));

			NVGcolor textColor = isHighlighted ? nvgRGB(0, 0, 0)
			                   : (empty ? nvgRGB(95, 100, 110) : nvgRGB(235, 237, 242));
			nvgFillColor(args.vg, textColor);
			nvgText(args.vg, 22.f, y + rowH / 2.f, title.c_str(), NULL);

			// Marker for the tune that plays / will play next
			if (isHighlighted) {
				float cy = y + rowH / 2.f;
				nvgBeginPath(args.vg);
				nvgMoveTo(args.vg, 8.f, cy - 4.f);
				nvgLineTo(args.vg, 8.f, cy + 4.f);
				nvgLineTo(args.vg, 15.f, cy);
				nvgClosePath(args.vg);
				nvgFillColor(args.vg, (active && i == playing) ? nvgRGB(35, 130, 65) : nvgRGB(140, 146, 158));
				nvgFill(args.vg);
			}
            // Selected-row controls: up, down and delete. Drawn in the LCD itself.
            if (isSel && module) {
                float cy = y + rowH / 2.f;
                const float xs[3] = {box.size.x - 56.f, box.size.x - 36.f, box.size.x - 16.f};
                for (int k = 0; k < 3; ++k) {
                    float x = xs[k];
                    bool enabled = (k == 0 ? i > 0 : (k == 1 ? i < SONG_COUNT - 1 : !module->songs[i].empty()));
                    nvgStrokeColor(args.vg, isHighlighted ? (enabled ? nvgRGB(35, 45, 55) : nvgRGB(170, 175, 183)) : (enabled ? nvgRGB(220, 224, 232) : nvgRGB(95, 100, 110)));
                    nvgStrokeWidth(args.vg, 1.8f);
                    nvgLineCap(args.vg, NVG_ROUND);
                    if (k < 2) {
                        float dir = k == 0 ? 1.f : -1.f;
                        nvgBeginPath(args.vg);
                        nvgMoveTo(args.vg, x, cy + 4.f * dir);
                        nvgLineTo(args.vg, x, cy - 4.f * dir);
                        nvgMoveTo(args.vg, x - 3.5f, cy - .5f * dir);
                        nvgLineTo(args.vg, x, cy - 4.f * dir);
                        nvgLineTo(args.vg, x + 3.5f, cy - .5f * dir);
                        nvgStroke(args.vg);
                    } else {
                        nvgBeginPath(args.vg);
                        nvgRect(args.vg, x - 3.5f, cy - 2.5f, 7.f, 7.f);
                        nvgMoveTo(args.vg, x - 5.f, cy - 4.f);
                        nvgLineTo(args.vg, x + 5.f, cy - 4.f);
                        nvgMoveTo(args.vg, x - 2.f, cy - 6.f);
                        nvgLineTo(args.vg, x + 2.f, cy - 6.f);
                        nvgStroke(args.vg);
                    }
                }
            }
		}
	}

	void onButton(const ButtonEvent& e) override {
		if (module && e.action == GLFW_PRESS && e.button == GLFW_MOUSE_BUTTON_LEFT) {
			int r = rowAt(e.pos.y);
            // Hit areas correspond to the three icons on the highlighted row.
            if (r == module->selectedSong && e.pos.x >= box.size.x - 66.f) {
                int action = e.pos.x < box.size.x - 46.f ? 0 :
                             (e.pos.x < box.size.x - 26.f ? 1 : 2);
                if (action == 2) module->updateSong(r, "");
                else {
                    int other = r + (action == 0 ? -1 : 1);
                    // Do not reorder while the audio thread is playing.
                    if (!module->activeDisplay.load() && other >= 0 && other < SONG_COUNT) {
                        std::string first = module->songs[r];
                        std::string second = module->songs[other];
                        module->updateSong(r, second);
                        module->updateSong(other, first);
                        module->selectedSong = other;
                        module->cueRequest = other;
                    }
                }
                e.consume(this);
                return;
            }
			module->selectedSong = r;     // paste/copy target
            double now=glfwGetTime();
            bool doubleClick=(r==lastClickRow && lastClickTime>=0. && now-lastClickTime<=0.35);
            lastClickRow=doubleClick ? -1 : r;
            lastClickTime=doubleClick ? -1. : now;
            if (doubleClick && !module->songs[r].empty())
                module->playTuneRequest.store(r); // audio thread handles transport
            else
                module->cueRequest = r; // single click cues, does not interrupt playback
			e.consume(this);
			return;
		}
		// Right-click etc. are not consumed, so the module's context menu still opens.
		Widget::onButton(e);
	}

	// File drops are delivered in LCD-local coordinates, so each row is a target.
	void onPathDrop(const PathDropEvent& e) override {
		if (!module || e.paths.empty()) { Widget::onPathDrop(e); return; }
		int target = rowAt(e.pos.y);
		for (const std::string& path : e.paths) {
			std::string ext = path;
			std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
			if (ext.size() < 4 || ext.substr(ext.size() - 4) != ".abc") continue;
			std::ifstream input(path.c_str(), std::ios::binary | std::ios::ate);
			if (!input) continue;
			std::streamoff length = input.tellg();
			if (length <= 0 || length > 1024 * 1024) continue;
			input.seekg(0, std::ios::beg);
			std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
			if (input.bad() || text.empty()) continue;
			module->updateSong(target, text);
			module->selectedSong = target;
			e.consume(this);
			return;
		}
		Widget::onPathDrop(e);
	}

	void confirmClear(int row) {
		if (!module || module->songs[row].empty()) return;
		std::string message = string::f("Clear Tune %d? This removes the tune from this patch.\nThe original .abc file is not deleted.", row + 1);
		if (osdialog_message(OSDIALOG_WARNING, OSDIALOG_OK_CANCEL, message.c_str()) == 1) {
			module->updateSong(row, "");
		}
	}

	// Ctrl+V / Ctrl+C while the mouse is over a row pastes into / copies from that row.
	void onHoverKey(const HoverKeyEvent& e) override {
		if (module && e.action == GLFW_PRESS && (e.key == GLFW_KEY_DELETE || e.key == GLFW_KEY_BACKSPACE)
			&& (e.mods & RACK_MOD_MASK) == 0) {
			int r = module->selectedSong;
			confirmClear(r);
			e.consume(this);
			return;
		}
		if (module && e.action == GLFW_PRESS && (e.mods & RACK_MOD_MASK) == RACK_MOD_CTRL) {
			int r = rowAt(e.pos.y);
			if (e.key == GLFW_KEY_V) {
				module->selectedSong = r;
				module->pasteFromClipboard(r);
				e.consume(this);
				return;
			}
			if (e.key == GLFW_KEY_C) {
				module->selectedSong = r;
				module->copyToClipboard(r);
				e.consume(this);
				return;
			}
		}
		Widget::onHoverKey(e);
	}
};

// Key LCD: reads the immutable score for the current transport tune.
struct KeyDisplay : widget::Widget {
    ABCSequencer* module=nullptr;
    void draw(const DrawArgs& args) override {
        nvgBeginPath(args.vg);
        nvgRoundedRect(args.vg,0.f,0.f,box.size.x,box.size.y,2.5f);
        nvgFillColor(args.vg,nvgRGB(0,0,0)); nvgFill(args.vg);
        auto font=APP->window->uiFont; if(!font) return;
        std::string text="---";
        if(module) {
            int song=module->playingSong.load();
            auto score=std::atomic_load(&module->scores[song]);
            if(score) text=score->keyLabel;
        }
        nvgFontSize(args.vg,10.f); nvgFontFaceId(args.vg,font->handle);
        nvgTextAlign(args.vg,NVG_ALIGN_CENTER|NVG_ALIGN_MIDDLE);
        nvgFillColor(args.vg,nvgRGB(235,237,242));
        nvgText(args.vg,box.size.x/2.f,box.size.y/2.f,text.c_str(),NULL);
    }
};
// --- Small readouts next to the Repeats and Next Tune controls ------------------------------------
struct ReadoutDisplay : widget::Widget {
	enum Kind { REPEATS, CURRENT_TUNE };
	ABCSequencer* module = nullptr;
	Kind kind = REPEATS;

	void draw(const DrawArgs& args) override {
		std::shared_ptr<window::Font> font = APP->window->uiFont;
		if (!font) return;

		nvgBeginPath(args.vg);
		nvgRoundedRect(args.vg, 0.f, 0.f, box.size.x, box.size.y, 2.5f);
		nvgFillColor(args.vg, nvgRGB(0, 0, 0));
		nvgFill(args.vg);

		std::string text;
		bool dim = false;
		if (kind == REPEATS) {
			bool on = module ? module->params[ABCSequencer::REPEAT_PARAM].getValue() > .5f : false;
			int c = module ? (int)std::round(module->params[ABCSequencer::REPEAT_COUNT_PARAM].getValue()) : 0;
			c = std::max(0, std::min(3, c));
			static const char* names[] = {"x2", "x3", "x4", "INF"};
			text = on ? names[c] : "OFF";
			dim = !on;
		} else {
			int p = module ? module->playingSong.load() : 0;
			text = std::to_string(p + 1);
		}

		nvgFontSize(args.vg, 11.5f);
		nvgFontFaceId(args.vg, font->handle);
		nvgTextAlign(args.vg, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
		nvgFillColor(args.vg, dim ? nvgRGB(95, 100, 110) : nvgRGB(235, 237, 242));
		nvgText(args.vg, box.size.x / 2.f, box.size.y / 2.f, text.c_str(), NULL);
	}
};

// Returns the first of the two res/ files that exists (so either spelling of a logo name works).
static std::string firstExistingRes(const std::string& a, const std::string& b) {
	std::string pa = asset::plugin(pluginInstance, a);
	if (system::isFile(pa)) return pa;
	return asset::plugin(pluginInstance, b);
}

// Loads a logo into 'w' and places it in the lower left corner of the panel.
// A logo whose size looks wrong (missing file, huge or non-finite) is hidden for good,
// so a bad SVG can never cover the panel. The size is written to Rack's log.txt.
static void setupLogo(widget::SvgWidget* w, const std::string& path, const Vec& panelSize) {
	const float maxLogo = 60.f;   // the logos should be about 36 px (12.24 mm); anything over 60 px is wrong
	// Distance from the left and bottom panel edges, in Rack pixels. 0 / 0 matches the Navigator module's logo spacing.
	// To nudge the logo: increase marginLeft to move it right, increase marginBottom to move it up.
	const float marginLeft = 36.f, marginBottom = 0.f;
	w->setSvg(APP->window->loadSvg(path));
	Vec sz = w->box.size;
	INFO("ABCSequencer logo %s size %.1f x %.1f px", path.c_str(), sz.x, sz.y);
	bool ok = std::isfinite(sz.x) && std::isfinite(sz.y)
		&& sz.x > 1.f && sz.y > 1.f && sz.x <= maxLogo && sz.y <= maxLogo;
	if (!ok) {
		WARN("ABCSequencer logo %s ignored (unexpected size)", path.c_str());
		w->visible = false;
		w->box.size = Vec(0.f, 0.f);
		return;
	}
	w->box.pos = Vec(marginLeft, panelSize.y - sz.y - marginBottom);
}


// Scrollable multiline ABC editor. The viewport stays 520 x 300; only its
  // content grows. No changes to the module, parser, or audio processing.
  struct ABCPopupEditor : ui::TextField {
      ABCSequencer* module = nullptr;
      int tune = 0;
      ABCPopupEditor() { multiline = true; box.size = Vec(500, 300); }
      void resizeForText() {
          size_t lines = 1;
          for (char c : text) if (c == '\n') ++lines;
          // Allow enough height for long pasted ABC files, including the last line.
          box.size.y = std::max(300.f, 18.f * (float)lines + 24.f);
      }
      void onChange(const event::Change& e) override {
          ui::TextField::onChange(e);
          resizeForText();
          if (module) module->updateSong(tune, text);
      }
  };
  struct ABCEditorScroll : ui::ScrollWidget {
      ABCPopupEditor* editor = nullptr;
      int lastCursor = -1;
      ABCEditorScroll() { box.size = Vec(520, 300); }
      void setEditor(ABCPopupEditor* e) {
          editor = e;
          editor->box.pos = Vec(0, 0);
          editor->resizeForText();
          container->addChild(editor);
      }
      void step() override {
          if (editor && editor->cursor != lastCursor) {
              lastCursor = editor->cursor;
              size_t n = std::min((size_t)std::max(0, lastCursor), editor->text.size());
              size_t line = 0;
              for (size_t i = 0; i < n; ++i) if (editor->text[i] == '\n') ++line;
              // Follow the insertion point on keyboard navigation and pastes.
              scrollTo(Rect(Vec(0.f, 18.f * (float)line), Vec(1.f, 22.f)));
          }
          ui::ScrollWidget::step();
      }
  };

// Export a single tune's text to an .abc file chosen by the user.
static void exportABCTune(ABCSequencer* m, int tune) {
    if (!m || tune < 0 || tune >= SONG_COUNT) return;
    std::string name = string::f("tune-%d.abc", tune + 1);
    osdialog_filters* filters = osdialog_filters_parse("ABC notation:abc");
    char* path = osdialog_file(OSDIALOG_SAVE, NULL, name.c_str(), filters);
    osdialog_filters_free(filters);
    if (!path) return;
    std::string filename(path);
    free(path);
    if (filename.size() < 4 || filename.substr(filename.size() - 4) != ".abc") filename += ".abc";
    std::ofstream output(filename.c_str(), std::ios::out | std::ios::binary | std::ios::trunc);
    if (!output) { WARN("ABCSequencer: could not open export file %s", filename.c_str()); return; }
    output << m->songs[tune];
    if (!output.good()) WARN("ABCSequencer: failed writing %s", filename.c_str());
}

struct ABCExportItem : MenuItem {
    ABCSequencer* module = nullptr;
    int tune = 0;
    void onAction(const event::Action& e) override {
        if (module) exportABCTune(module, tune);
    }
};

struct ABCEditorMenuItem : MenuItem {
    ABCSequencer* module = nullptr;
    int tune = 0;
    Menu* createChildMenu() override {
        Menu* menu = new Menu;
        menu->addChild(createMenuLabel(string::f("Edit Tune %d", tune + 1)));
        auto* editor = new ABCPopupEditor;
        editor->module = module;
        editor->tune = tune;
        if (module) editor->setText(module->songs[tune]);
        auto* scroll = new ABCEditorScroll;
        scroll->setEditor(editor);
        menu->addChild(scroll);
        auto* exportItem = new ABCExportItem;
        exportItem->module = module;
        exportItem->tune = tune;
        exportItem->text = "Export to .abc file...";
        menu->addChild(exportItem);
        menu->addChild(createMenuLabel("Edits are saved to the patch automatically"));
        return menu;
    }
};

// EDIT button below the LCD. Opens the selected tune's editor at the button, not at the right-click location.
struct ABCEditButton : ui::Button {
    ABCSequencer* module = nullptr;
    ABCEditButton() { text = "EDIT"; box.size = Vec(52, 23); }
    void onAction(const event::Action& e) override {
        ui::Button::onAction(e);
        if (!module) return;
        int tune = std::max(0, std::min(SONG_COUNT - 1, module->selectedSong));
        Menu* menu = createMenu();
        menu->box.pos = getAbsoluteOffset(Vec(0, box.size.y));
        menu->addChild(createMenuLabel(string::f("Edit Tune %d", tune + 1)));
        auto* editor = new ABCPopupEditor;
        editor->module = module;
        editor->tune = tune;
        editor->setText(module->songs[tune]);
        auto* scroll = new ABCEditorScroll;
        scroll->setEditor(editor);
        menu->addChild(scroll);
        auto* exportItem = new ABCExportItem;
        exportItem->module = module;
        exportItem->tune = tune;
        exportItem->text = "Export to .abc file...";
        menu->addChild(exportItem);
        menu->addChild(createMenuLabel("Changes are stored in the patch"));
    }
};

struct BPMEntry : ui::TextField {
    ABCSequencer* module = nullptr;
    BPMEntry() { box.size = Vec(170, 24); }
    void onChange(const event::Change& e) override {
        ui::TextField::onChange(e);
        if (!module) return;
        char* end = nullptr;
        double value = std::strtod(text.c_str(), &end);
        if (end != text.c_str() && *end == '\0' && value >= 20. && value <= 300.)
            module->fallbackBPM = (float)value;
    }
};

struct ABCSequencerWidget : ModuleWidget {
	widget::SvgWidget* panelDark = nullptr;
	widget::SvgWidget* panelLight = nullptr;
	widget::SvgWidget* logoDark = nullptr;    // artwork for the dark panel
	widget::SvgWidget* logoLight = nullptr;   // artwork for the light panel

	ABCSequencerWidget(ABCSequencer* module) {
		setModule(module);
		INFO("ABCSequencer BUILD MARKER 16HP-v13.28-scroll-editor loaded");
		// 16 HP wide (15 px per HP) x standard 380 px height
		box.size = Vec(RACK_GRID_WIDTH * 16, RACK_GRID_HEIGHT);

		// Both panels are added first (so they sit behind everything else);
		// step() shows only the one that matches the selected theme.
		panelDark = new widget::SvgWidget;
		panelDark->setSvg(APP->window->loadSvg(asset::plugin(pluginInstance,"res/ABCSequencer-dark.svg")));
		addChild(panelDark);
		panelLight = new widget::SvgWidget;
		panelLight->setSvg(APP->window->loadSvg(asset::plugin(pluginInstance,"res/ABCSequencer-light.svg")));
		addChild(panelLight);

		// Logos, lower left (the files go in this plugin's res/ folder)
		logoDark = new widget::SvgWidget;
		setupLogo(logoDark, asset::plugin(pluginInstance, "res/logo-dark.svg"), box.size);
		addChild(logoDark);
		logoLight = new widget::SvgWidget;
		setupLogo(logoLight, firstExistingRes("res/logo-light.svg", "res/logo-right.svg"), box.size);
		addChild(logoLight);

		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH,0)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x-2*RACK_GRID_WIDTH,0)));
		addChild(createWidget<ScrewSilver>(Vec(RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));
		addChild(createWidget<ScrewSilver>(Vec(box.size.x-2*RACK_GRID_WIDTH, RACK_GRID_HEIGHT - RACK_GRID_WIDTH)));

		// LCD: four tune titles
		auto* lcd = new TuneDisplay;
		lcd->module = module;
		lcd->box.pos = Vec(8, 24);
		lcd->box.size = Vec(224, 66);
		addChild(lcd);
        // Editor access under the LCD, to the right of the Copy/Paste Tunes label.
        auto* editButton = new ABCEditButton;
        editButton->module = module;
        editButton->box.pos = Vec(174, 98);
        addChild(editButton);

		// Repeats: toggle, count knob, readout
		addParam(createParamCentered<CKSS>(Vec(77,139),module,ABCSequencer::REPEAT_PARAM));
		addParam(createParamCentered<RoundSmallBlackKnob>(Vec(28,166),module,ABCSequencer::REPEAT_COUNT_PARAM));
		auto* repeatsReadout = new ReadoutDisplay;
		repeatsReadout->module = module; repeatsReadout->kind = ReadoutDisplay::REPEATS;
		repeatsReadout->box.size = Vec(30, 16);
		repeatsReadout->box.pos = Vec(62, 158);
		addChild(repeatsReadout);

		// Next Tune: Next button, continue-to-next toggle, current tune readout; Prev button
		addParam(createParamCentered<LEDButton>(Vec(120,166),module,ABCSequencer::PREV_PARAM));
		addParam(createParamCentered<CKSS>(Vec(163,139),module,ABCSequencer::ADVANCE_PARAM));
		auto* tuneReadout = new ReadoutDisplay;
		tuneReadout->module = module; tuneReadout->kind = ReadoutDisplay::CURRENT_TUNE;
		tuneReadout->box.size = Vec(30, 16);
		tuneReadout->box.pos = Vec(148, 158);
		addChild(tuneReadout);
		addParam(createParamCentered<LEDButton>(Vec(208,166),module,ABCSequencer::NEXT_PARAM));

		// Transport buttons (above their jacks)
		addParam(createParamCentered<LEDButton>(Vec(128,195),module,ABCSequencer::PLAY_PARAM));
		// RESET remains available by trigger input, but has no panel button.
		addParam(createParamCentered<LEDButton>(Vec(168,195),module,ABCSequencer::STOP_PARAM));

		// Status LEDs beside the Play / Reset / Stop labels
		addChild(createLightCentered<SmallLight<GreenLight>>(Vec(151,220),module,ABCSequencer::PLAY_LIGHT));
		
		addChild(createLightCentered<SmallLight<RedLight>>(Vec(191,220),module,ABCSequencer::STOP_LIGHT));

		// Input jacks
		addInput(createInputCentered<PJ301MPort>(Vec(26,240),module,ABCSequencer::PREV_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(62,240),module,ABCSequencer::NEXT_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(98,240),module,ABCSequencer::CLOCK_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(134,240),module,ABCSequencer::PLAY_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(170,240),module,ABCSequencer::RESET_INPUT));
		addInput(createInputCentered<PJ301MPort>(Vec(206,240),module,ABCSequencer::STOP_INPUT));

        addInput(createInputCentered<PJ301MPort>(Vec(24,315),module,ABCSequencer::QUANT_INPUT));
        addOutput(createOutputCentered<PJ301MPort>(Vec(62,315),module,ABCSequencer::QUANT_OUTPUT));
        auto* keyDisplay=new KeyDisplay;
        keyDisplay->module=module;
        keyDisplay->box.pos=Vec(79,263);
        keyDisplay->box.size=Vec(44,17);
        addChild(keyDisplay);
        addOutput(createOutputCentered<PJ301MPort>(Vec(100,293),module,ABCSequencer::KEY_OUTPUT));
        addOutput(createOutputCentered<PJ301MPort>(Vec(160,295),module,ABCSequencer::CLOCK_OUTPUT));
		// Outputs
		addOutput(createOutputCentered<PJ301MPort>(Vec(160,340),module,ABCSequencer::PITCH_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(202,340),module,ABCSequencer::GATE_OUTPUT));
		addOutput(createOutputCentered<PJ301MPort>(Vec(202,295),module,ABCSequencer::EOC_OUTPUT));
        addOutput(createOutputCentered<PJ301MPort>(Vec(89,332),module,ABCSequencer::CHORD_PITCH_OUTPUT));
        addOutput(createOutputCentered<PJ301MPort>(Vec(115,332),module,ABCSequencer::CHORD_GATE_OUTPUT));
	}

	void step() override {
		ABCSequencer* m = getModule<ABCSequencer>();
		bool dark = m ? m->darkPanel : true;   // module browser preview uses the dark panel
		if (panelDark) panelDark->visible = dark;
		if (panelLight) panelLight->visible = !dark;
		// A logo that setupLogo() rejected has zero size and stays hidden
		if (logoDark) logoDark->visible = dark && logoDark->box.size.x > 0.f;
		if (logoLight) logoLight->visible = !dark && logoLight->box.size.x > 0.f;
		ModuleWidget::step();
	}

	void appendContextMenu(Menu* menu) override {
		ABCSequencer* m = getModule<ABCSequencer>();
		if (!m) return;

		menu->addChild(new MenuSeparator);
		menu->addChild(createMenuLabel("Panel theme"));
		menu->addChild(createCheckMenuItem("Dark panel", "",
			[=]() { return m->darkPanel; },
			[=]() { m->darkPanel = true; }
		));
		menu->addChild(createCheckMenuItem("Light panel", "",
			[=]() { return !m->darkPanel; },
			[=]() { m->darkPanel = false; }
		));

		menu->addChild(new MenuSeparator);
        menu->addChild(createMenuLabel("External clock resolution"));
        menu->addChild(createCheckMenuItem("1 PPQN", "", [=](){return m->externalPPQN==1;}, [=](){m->externalPPQN=1;}));
        menu->addChild(createCheckMenuItem("4 PPQN", "", [=](){return m->externalPPQN==4;}, [=](){m->externalPPQN=4;}));
        menu->addChild(createCheckMenuItem("24 PPQN", "", [=](){return m->externalPPQN==24;}, [=](){m->externalPPQN=24;}));
        menu->addChild(createMenuLabel(string::f("Fallback BPM: %.0f",m->fallbackBPM)));
        auto* bpmEntry = new BPMEntry;
        bpmEntry->module = m;
        bpmEntry->setText(string::f("%.0f",m->fallbackBPM));
        menu->addChild(bpmEntry);
		menu->addChild(new MenuSeparator);
        menu->addChild(createSubmenuItem("End of tune list", "", [=](Menu* sub) {
              sub->addChild(createCheckMenuItem("Loop to first tune", "", [=](){return !m->stopAtEndOfList;}, [=](){m->stopAtEndOfList=false;}));
              sub->addChild(createCheckMenuItem("Stop playback", "", [=](){return m->stopAtEndOfList;}, [=](){m->stopAtEndOfList=true;}));
          }));
          menu->addChild(createSubmenuItem("EOC trigger mode", "", [=](Menu* sub) {
            static const char* labels[]={"Plugin Repeat", "ABC Repeat", "Next Tune"};
            for(int mode=0;mode<3;++mode)
                sub->addChild(createCheckMenuItem(labels[mode], "",
                    [=](){return m->eocMode.load()==mode;},
                    [=](){m->eocMode.store(mode);}));
        }));
        menu->addChild(createSubmenuItem("Key tonic output octave", "", [=](Menu* sub) {
            for (int octave=-4; octave<=4; ++octave) {
                sub->addChild(createCheckMenuItem(string::f("Octave %d", octave), "",
                    [=](){ return m->keyOutputOctave.load()==octave; },
                    [=](){ m->keyOutputOctave.store(octave); }));
            }
        }));
        menu->addChild(createMenuLabel("Tunes"));
		for (int i = 0; i < SONG_COUNT; i++) {
			std::string name = string::f("Tune %d: %s", i + 1,
				m->titles[i].empty() ? "(empty)" : m->titles[i].c_str());
			menu->addChild(createSubmenuItem(name, "", [=](Menu* sub) {
				auto* editItem = new ABCEditorMenuItem;
                editItem->module = m;
                editItem->tune = i;
                editItem->text = "Edit ABC (popup)";
                editItem->rightText = RIGHT_ARROW;
                sub->addChild(editItem);
                sub->addChild(createMenuItem("Export .abc...", "", [=]() { exportABCTune(m, i); }));
                sub->addChild(createMenuItem("Paste ABC from clipboard", "", [=]() {
					m->selectedSong = i;
					m->pasteFromClipboard(i);
				}));
				sub->addChild(createMenuItem("Copy ABC to clipboard", "", [=]() {
					m->copyToClipboard(i);
				}));
				sub->addChild(createMenuItem("Clear tune", "", [=]() {
					m->updateSong(i, "");
				}));
			}));
		}
	}
};

Model* modelABCSequencer=createModel<ABCSequencer,ABCSequencerWidget>("ABCSequencer");
