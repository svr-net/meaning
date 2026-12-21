// Facts read from prose: who or what (a name), a relation of a fixed schema, and whom or what (a name), a value with its unit
// and attribute, or a date. Nothing else of the sentence is kept: no verb, no adjective, no clause, no word outside the names.
//
//   std::vector<pr::Fact> pr::extract(text)   the facts of a text (UTF-8), each with the span of the sentence it was read from
//
// A name names one individual (a run of capitalized words: "Marie Curie", "University of Chicago") or a kind of thing (the head
// noun of a noun phrase with at most two noun or adjective modifiers before it, lowercased, its head singular: "light energy",
// "red blood cell"); a name is at most 5 words and never a clause. Which of the two it names is meaning, and is handed on
// (Arg.kind_name): Bill the person and a bill are two things. How the reader tells (a capital letter, a determiner) is grammar,
// and is not: a word that starts a sentence is a name when the text writes it capitalized elsewhere and never in lower case, or
// when the relation holds of individuals ("Montmartre is located in Paris"). A noun phrase with "the" ("the city", "the
// meeting") refers to one particular thing the text does not name: what is said of it is not said of the kind, so it gives no
// fact, unless the phrase says what something is ("Mumbai is the largest city in India"). A kind's name said with a qualifier
// or a quantifier ("great leaders", "most cancers") names some of its things, not the kind: as a subject it gives no fact. A
// sentence that says how often ("sometimes", "usually") states what may be so (hedged). The relations (kRels) are a closed schema:
// the verbs and relational nouns of the lexicon below map onto them ("founded", "established" and "set up" are all founded;
// "X is the capital of Y" is capital_of), so the facts keep no word of the source but its names.
//
// What it reads (one clause per sentence, the sentence's main clause):
//   NP be NP [of NP] [in NP]            is_a, the relational nouns (capital_of, part_of, member_of, leader_of, ...), located_in
//   NP be VERB-ed [by NP] [PREP NP]     the verb's relation, its ends swapped (passive): "was founded by", "is located in"
//   NP VERB [PREP] NP [, NP] [and NP]   the verb's relation, one fact per object
//   numbers                             population, area, length, height, ... with their unit; "has four chambers" (a count)
//   dates                               "in 1876", "on July 4, 1776", "(1879-1955)", "born in 1732": the fact's date
// A sentence whose subject is a pronoun (it, he, she, they, this) takes the subject of the sentence before it, when that sentence
// had one. Questions, conditionals and sentences with no verb of the lexicon give no fact.
//
// Standalone (the standard library only): the engine includes it (src/meaning.cpp), and tests/prose_tool.cpp alone.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pr {

// ---------------------------------------------------------------- the schema
enum : uint16_t {
  R_NONE = 0,
  R_IS_A, R_SAME_AS, R_PART_OF, R_HAS_PART, R_MEMBER_OF, R_MADE_OF, R_LOCATED_IN, R_CAPITAL_OF, R_SEAT_OF, R_BORDERS,
  R_FLOWS_INTO, R_LIVES_IN, R_FOUND_IN, R_BORN_IN, R_DIED_IN, R_BORN, R_DIED, R_CHILD_OF, R_PARENT_OF, R_SPOUSE_OF,
  R_LEADER_OF, R_FOUNDED, R_WROTE, R_CREATED, R_INVENTED, R_DISCOVERED, R_BUILT, R_DESIGNED, R_DEVELOPED, R_WORKS_FOR,
  R_STUDIED_AT, R_WON, R_DEFEATED, R_CAUSES, R_PREVENTS, R_INCREASES, R_DECREASES, R_AFFECTS, R_REQUIRES, R_USES,
  R_PRODUCES, R_CONVERTS, R_ABSORBS, R_RELEASES, R_EATS, R_PROTECTS, R_CONTROLS, R_TRANSPORTS, R_STORES, R_USED_FOR,
  R_CONNECTS, R_TREATS, R_INFECTS, R_ORBITS, R_NAMED_AFTER, R_OCCURRED, R_SUPPORTS, R_OPPOSES, R_INFLUENCED, R_QUANTITY,
  R_COUNT, R_OWNS
};
struct RelInfo { const char* name; const char* inverse; bool transitive, symmetric; };
// name, how it reads from its object, whether it chains (a of b, b of c: a of c) and whether it reads both ways
const RelInfo kRels[] = {
    {"", "", false, false},
    {"is_a", "has_kind", true, false},          {"same_as", "same_as", false, true},       {"part_of", "has_part", true, false},
    {"has_part", "part_of", true, false},       {"member_of", "has_member", false, false}, {"made_of", "material_of", false, false},
    {"located_in", "location_of", true, false}, {"capital_of", "has_capital", false, false}, {"seat_of", "has_seat", false, false},
    {"borders", "borders", false, true},        {"flows_into", "receives", false, false},   {"lives_in", "home_of", false, false},
    {"found_in", "has_in_it", false, false},    {"born_in", "birthplace_of", false, false}, {"died_in", "deathplace_of", false, false},
    {"born", "birth_of", false, false},         {"died", "death_of", false, false},        {"child_of", "parent_of", false, false},
    {"parent_of", "child_of", false, false},    {"spouse_of", "spouse_of", false, true},   {"leader_of", "led_by", false, false},
    {"founded", "founded_by", false, false},    {"wrote", "written_by", false, false},     {"created", "created_by", false, false},
    {"invented", "invented_by", false, false},  {"discovered", "discovered_by", false, false}, {"built", "built_by", false, false},
    {"designed", "designed_by", false, false},  {"developed", "developed_by", false, false}, {"works_for", "employs", false, false},
    {"studied_at", "alma_mater_of", false, false}, {"won", "won_by", false, false},        {"defeated", "defeated_by", false, false},
    {"causes", "caused_by", false, false},      {"prevents", "prevented_by", false, false}, {"increases", "increased_by", false, false},
    {"decreases", "decreased_by", false, false}, {"affects", "affected_by", false, false}, {"requires", "required_by", false, false},
    {"uses", "used_by", false, false},          {"produces", "produced_by", false, false}, {"converts", "converted_by", false, false},
    {"absorbs", "absorbed_by", false, false},   {"releases", "released_by", false, false}, {"eats", "eaten_by", false, false},
    {"protects", "protected_by", false, false}, {"controls", "controlled_by", false, false}, {"transports", "transported_by", false, false},
    {"stores", "stored_by", false, false},      {"used_for", "done_with", false, false},   {"connects", "connects", false, true},
    {"treats", "treated_by", false, false},     {"infects", "infected_by", false, false},  {"orbits", "orbited_by", false, false},
    {"named_after", "namesake_of", false, false}, {"occurred", "time_of", false, false},   {"supports", "supported_by", false, false},
    {"opposes", "opposed_by", false, false},    {"influenced", "influenced_by", false, false}, {"quantity", "quantity_of", false, false},
    {"count", "count_of", false, false},        {"owns", "owned_by", false, false}};
constexpr uint16_t kRelN = sizeof kRels / sizeof kRels[0];
const char* rel_name(uint16_t r) { return r < kRelN ? kRels[r].name : ""; }
uint16_t rel_code(const std::string& s) {
  for (uint16_t i = 1; i < kRelN; i++) if (s == kRels[i].name) return i;
  return R_NONE;
}

// The schema's trees: the hierarchies a program expands into nested spheres when it runs. A tree is stated by its relation
// (a poodle is_a dog: the poodle lies in the dog) and what holds a name reads as `above` ("is", "lies in"). In an exclusive
// tree two names neither of which holds the other share nothing (two places lie apart); in the others they may cross (some
// mammals are pets). A relation places its subject in a tree, and a mark follows its object up one (born in Warsaw: born
// in Poland). The engine knows no relation by name: it reads these tables.
struct TreeInfo { const char* name; uint16_t rel; const char* above; bool exclusive; };
const TreeInfo kTrees[] = {{"", R_NONE, "", false}, {"kind", R_IS_A, "is", false}, {"place", R_LOCATED_IN, "lies in", true}};
constexpr uint8_t kTreeN = sizeof kTrees / sizeof kTrees[0];
struct RelTree { uint16_t rel; uint8_t places_in, lifts_in; };   // a relation, the tree it places its subject in, the tree its object follows up
const RelTree kRelTrees[] = {{R_IS_A, 1, 0},     {R_LOCATED_IN, 2, 0}, {R_CAPITAL_OF, 2, 0}, {R_PART_OF, 2, 0},
                             {R_BORN_IN, 0, 2},  {R_DIED_IN, 0, 2},    {R_LIVES_IN, 0, 2},   {R_FOUND_IN, 0, 2}};
uint8_t rel_places_in(uint16_t r) {
  for (const RelTree& t : kRelTrees) if (t.rel == r) return t.places_in;
  return 0;
}
uint8_t rel_lifts_in(uint16_t r) {
  for (const RelTree& t : kRelTrees) if (t.rel == r) return t.lifts_in;
  return 0;
}

// Attributes of a value, and units.
const char* const kAttrs[] = {"", "population", "area", "length", "height", "width", "depth", "mass", "temperature", "speed",
                              "age", "distance", "duration", "volume", "diameter", "cost", "percentage", "elevation", "density",
                              "count", "size", "energy", "power", "pressure", "frequency"};
constexpr uint8_t kAttrN = sizeof kAttrs / sizeof kAttrs[0];
uint8_t attr_code(const char* s) { for (uint8_t i = 1; i < kAttrN; i++) if (!strcmp(kAttrs[i], s)) return i; return 0; }
const char* const kUnits[] = {"", "km", "m", "cm", "mm", "mi", "ft", "in", "kg", "g", "lb", "t", "km2", "mi2", "ha", "acre",
                              "c", "f", "k", "km/h", "mph", "m/s", "year", "month", "week", "day", "hour", "minute", "second",
                              "l", "ml", "gal", "usd", "eur", "gbp", "percent", "person", "w", "kw", "mw", "j", "kcal", "hz",
                              "mhz", "ghz", "pa", "kpa", "atm", "m2", "ft2", "m3", "ly", "au", "mg", "mm2", "kb", "mb", "gb"};
constexpr uint8_t kUnitN = sizeof kUnits / sizeof kUnits[0];
uint8_t unit_code(const char* s) { for (uint8_t i = 1; i < kUnitN; i++) if (!strcmp(kUnits[i], s)) return i; return 0; }

// ---------------------------------------------------------------- facts
enum : uint8_t { A_NONE = 0, A_NAME = 1, A_VALUE = 2, A_DATE = 3 };
enum : uint8_t { N_CONCEPT = 0, N_PROPER = 1 };
struct Arg {
  uint8_t kind = A_NONE;
  std::string name;   // A_NAME
  uint8_t ntype = N_CONCEPT;  // A_NAME: the reader's own (a capitalised name or a common noun): grammar, used while reading
  bool kind_name = false;     // A_NAME: the name names a kind of thing, not one individual: meaning, handed on
  bool particular = false;    // A_NAME, the reader's own: one thing the text refers to ("the city") but does not name
  bool ambiguous = false;     // A_NAME, the reader's own: a sentence's first word, which may be a name or a kind's word
  bool narrowed = false;      // A_NAME, the reader's own: a kind's name said with a qualifier or a quantifier it drops ("great
                              // leaders", "most cancers"): some things of the kind, not the kind
  std::string as_written;     // A_NAME, the reader's own, when ambiguous: the word as written (its name, if it is one)
  double value = 0;   // A_VALUE: value, unit, attribute
  uint8_t unit = 0, attr = 0;
  int32_t year = 0;   // A_DATE (or a fact's date): year (negative: BCE), month, day (0: not said)
  uint8_t month = 0, day = 0;
};
struct Fact {
  Arg s, o;
  uint16_t rel = R_NONE;
  bool neg = false, hedged = false;
  int32_t year = 0;                // when the fact happened, when said ("in 1876"); 0: not said
  uint32_t count = 0;              // "has four chambers": 4
  uint32_t off = 0, len = 0, line = 0;  // the sentence: its offset and length in the text, its line (from 1)
};

// ---------------------------------------------------------------- the lexicon
enum : uint8_t {
  T_WORD, T_DET, T_PREP, T_PRON, T_BE, T_HAVE, T_DO, T_MODAL, T_NEG, T_CONJ, T_WH, T_ADV, T_NUM, T_PUNCT, T_TO, T_THERE, T_VERB
};
enum : uint8_t { F_BASE = 1, F_S = 2, F_PAST = 4, F_PP = 8, F_ING = 16 };
// A verb: its lemma, its irregular past and participle ("" regular), and the relations it states: with a direct object
// (direct), and after each preposition (preps: "of:made_of,in:found_in"). A relation's ends are subject -> object in the
// active voice; in the passive the subject is the object ("was invented by X": X invented the subject).
struct VerbSpec { const char* lemma; const char* past; const char* pp; uint16_t direct; const char* preps; };
const VerbSpec kVerbs[] = {
    {"invent", "", "", R_INVENTED, ""},           {"discover", "", "", R_DISCOVERED, ""},   {"found", "", "", R_FOUNDED, ""},
    {"establish", "", "", R_FOUNDED, ""},         {"co-found", "", "", R_FOUNDED, ""},      {"write", "wrote", "written", R_WROTE, ""},
    {"author", "", "", R_WROTE, ""},              {"publish", "", "", R_WROTE, ""},         {"compose", "", "", R_CREATED, ""},
    {"paint", "", "", R_CREATED, ""},             {"create", "", "", R_CREATED, ""},        {"sculpt", "", "", R_CREATED, ""},
                {"design", "", "", R_DESIGNED, ""},       {"develop", "", "", R_DEVELOPED, ""},
    {"build", "built", "built", R_BUILT, ""},     {"construct", "", "", R_BUILT, ""},       {"erect", "", "", R_BUILT, ""},
    {"lead", "led", "led", R_LEADER_OF, "to:causes"}, {"rule", "", "", R_LEADER_OF, ""},    {"govern", "", "", R_LEADER_OF, ""},
    {"command", "", "", R_LEADER_OF, ""},                 
    {"defeat", "", "", R_DEFEATED, ""},           {"conquer", "", "", R_DEFEATED, ""},      {"beat", "beat", "beaten", R_DEFEATED, ""},
    {"marry", "", "", R_SPOUSE_OF, "to:spouse_of"}, {"win", "won", "won", R_WON, ""},      {"join", "", "", R_MEMBER_OF, ""},
    {"contain", "", "", R_HAS_PART, ""},          {"include", "", "", R_HAS_PART, ""},      {"comprise", "", "", R_HAS_PART, "of:has_part"},
    {"consist", "", "", R_NONE, "of:has_part"},   {"compose", "", "", R_CREATED, "of:has_part"}, {"cause", "", "", R_CAUSES, ""},
    {"result", "", "", R_NONE, "in:causes,from:caused_by"}, {"trigger", "", "", R_CAUSES, ""}, {"induce", "", "", R_CAUSES, ""},
    {"prevent", "", "", R_PREVENTS, ""},          {"inhibit", "", "", R_PREVENTS, ""},      {"block", "", "", R_PREVENTS, ""},
    {"suppress", "", "", R_PREVENTS, ""},         {"increase", "", "", R_INCREASES, ""},    {"raise", "", "", R_INCREASES, ""},
    {"boost", "", "", R_INCREASES, ""},           {"enhance", "", "", R_INCREASES, ""},     
    {"stimulate", "", "", R_INCREASES, ""},       {"reduce", "", "", R_DECREASES, ""},      {"decrease", "", "", R_DECREASES, ""},
    {"lower", "", "", R_DECREASES, ""},           {"lessen", "", "", R_DECREASES, ""},      {"weaken", "", "", R_DECREASES, ""},
    {"affect", "", "", R_AFFECTS, ""},            {"influence", "", "", R_INFLUENCED, ""},  
    {"inspire", "", "", R_INFLUENCED, ""},        {"require", "", "", R_REQUIRES, ""},      {"need", "", "", R_REQUIRES, ""},
    {"depend", "", "", R_NONE, "on:requires,upon:requires"}, {"rely", "", "", R_NONE, "on:requires,upon:requires"},
    {"use", "", "", R_USES, "for:used_for,as:is_a"}, {"utilize", "", "", R_USES, ""}, {"consume", "", "", R_EATS, ""},
    {"produce", "", "", R_PRODUCES, ""},          {"generate", "", "", R_PRODUCES, ""},     {"secrete", "", "", R_PRODUCES, ""},
    {"synthesize", "", "", R_PRODUCES, ""},       {"yield", "", "", R_PRODUCES, ""},        {"make", "made", "made", R_NONE, "of:made_of,from:made_of"},
    {"convert", "", "", R_CONVERTS, "into:produces"}, {"transform", "", "", R_CONVERTS, "into:produces"}, {"absorb", "", "", R_ABSORBS, ""},
    {"release", "", "", R_RELEASES, ""},          {"emit", "", "", R_RELEASES, ""},         {"excrete", "", "", R_RELEASES, ""},
    {"eat", "ate", "eaten", R_EATS, ""},          {"feed", "fed", "fed", R_NONE, "on:eats,upon:eats"}, {"prey", "", "", R_NONE, "on:eats,upon:eats"},
    {"protect", "", "", R_PROTECTS, "from:prevents,against:prevents"}, {"defend", "", "", R_PROTECTS, ""}, {"shield", "", "", R_PROTECTS, ""},
    {"control", "", "", R_CONTROLS, ""},          {"regulate", "", "", R_CONTROLS, ""},     
              {"transport", "", "", R_TRANSPORTS, ""},  {"transmit", "", "", R_TRANSPORTS, ""},
            {"store", "", "", R_STORES, ""},          {"connect", "", "", R_CONNECTS, "to:connects,with:connects"},
    {"link", "", "", R_CONNECTS, "to:connects,with:connects"}, {"join", "", "", R_MEMBER_OF, ""}, {"treat", "", "", R_TREATS, ""},
    {"cure", "", "", R_TREATS, ""},               {"infect", "", "", R_INFECTS, ""},        {"border", "", "", R_BORDERS, ""},
    {"flow", "", "", R_NONE, "into:flows_into,to:flows_into,through:flows_into"}, {"drain", "", "", R_NONE, "into:flows_into"},
    {"live", "", "", R_NONE, "in:lives_in,on:lives_in"}, {"inhabit", "", "", R_LIVES_IN, ""}, {"dwell", "", "", R_NONE, "in:lives_in"},
    {"grow", "grew", "grown", R_NONE, ""}, {"occur", "", "", R_NONE, "in:found_in"}, {"locate", "", "", R_NONE, "in:located_in,on:located_in,at:located_in,near:located_in"},
    {"situate", "", "", R_NONE, "in:located_in,on:located_in,at:located_in"}, {"find", "found", "found", R_NONE, "in:found_in,on:found_in,at:found_in"},
    {"bear", "bore", "born", R_NONE, "in:born_in,at:born_in,on:born"}, {"die", "", "", R_NONE, "in:died_in,at:died_in,on:died"},
    {"name", "", "", R_NONE, "after:named_after,for:named_after"}, {"call", "", "", R_NONE, ""}, {"know", "knew", "known", R_NONE, "as:same_as"},
    {"become", "became", "become", R_IS_A, ""},   {"support", "", "", R_SUPPORTS, ""},      {"oppose", "", "", R_OPPOSES, ""},
    {"orbit", "", "", R_ORBITS, ""},              {"belong", "", "", R_NONE, "to:part_of"}, {"attend", "", "", R_STUDIED_AT, ""},
    {"graduate", "", "", R_NONE, "from:studied_at"}, {"study", "", "", R_NONE, "at:studied_at"}, {"work", "", "", R_NONE, "for:works_for,at:works_for"},
    {"serve", "", "", R_NONE, "as:is_a"},         {"employ", "", "", R_NONE, ""},           {"happen", "", "", R_NONE, ""},
    {"elect", "", "", R_NONE, "as:is_a"},         {"appoint", "", "", R_NONE, "as:is_a"},   {"crown", "", "", R_NONE, ""},
    {"weigh", "", "", R_NONE, ""},                {"cover", "", "", R_NONE, ""},            {"measure", "", "", R_NONE, ""},
    {"encompass", "", "", R_HAS_PART, ""},        {"surround", "", "", R_NONE, ""},         {"kill", "", "", R_DEFEATED, ""},
    {"destroy", "", "", R_DEFEATED, ""},          {"capture", "", "", R_DEFEATED, ""},      {"invade", "", "", R_DEFEATED, ""},
    {"digest", "", "", R_NONE, ""},               {"cross", "", "", R_NONE, ""},            {"discover", "", "", R_DISCOVERED, ""},
    {"identify", "", "", R_NONE, ""},       {"describe", "", "", R_NONE, ""},         {"define", "", "", R_NONE, "as:is_a"},
    {"consider", "", "", R_NONE, ""},             {"regard", "", "", R_NONE, "as:is_a"},    {"classify", "", "", R_NONE, "as:is_a"},
    {"represent", "", "", R_NONE, ""},            {"own", "", "", R_OWNS, ""},          
               {"destroy", "", "", R_DEFEATED, ""},      {"damage", "", "", R_AFFECTS, ""},
    {"harm", "", "", R_AFFECTS, ""},              {"pollute", "", "", R_AFFECTS, ""},       {"form", "", "", R_NONE, ""},
};
// Verbs of no relation: they end a noun phrase and give no fact ("tend", "seem", "argue"); lemma, past, participle.
const char* const kOtherVerbs[][3] = {
    {"accept", "", ""}, {"achieve", "", ""}, {"act", "", ""}, {"add", "", ""}, {"admit", "", ""}, {"agree", "", ""}, {"allow", "", ""},
    {"appear", "", ""}, {"apply", "", ""}, {"argue", "", ""}, {"arise", "arose", "arisen"}, {"arrive", "", ""}, {"ask", "", ""},
    {"assume", "", ""}, {"avoid", "", ""}, {"base", "", ""}, {"begin", "began", "begun"}, {"believe", "", ""}, {"bring", "brought", "brought"},
    {"buy", "bought", "bought"}, {"calculate", "", ""}, {"catch", "caught", "caught"}, {"change", "", ""}, {"check", "", ""},
    {"choose", "chose", "chosen"}, {"claim", "", ""}, {"come", "came", "come"}, {"compare", "", ""}, {"complete", "", ""}, {"concern", "", ""},
    {"conclude", "", ""}, {"continue", "", ""}, {"cut", "cut", "cut"}, {"decide", "", ""}, {"demonstrate", "", ""}, {"deny", "", ""},
    {"determine", "", ""}, {"differ", "", ""}, {"disappear", "", ""}, {"discuss", "", ""}, {"divide", "", ""}, {"draw", "drew", "drawn"},
    {"drink", "drank", "drunk"}, {"drive", "drove", "driven"}, {"earn", "", ""}, {"emerge", "", ""}, {"enable", "", ""}, {"encourage", "", ""},
    {"enjoy", "", ""}, {"ensure", "", ""}, {"enter", "", ""}, {"examine", "", ""}, {"exist", "", ""}, {"expand", "", ""}, {"expect", "", ""},
    {"explain", "", ""}, {"explore", "", ""}, {"express", "", ""}, {"extend", "", ""}, {"fail", "", ""}, {"fall", "fell", "fallen"},
    {"feel", "felt", "felt"}, {"fight", "fought", "fought"}, {"fill", "", ""}, {"finish", "", ""}, {"follow", "", ""}, {"forget", "forgot", "forgotten"},
    {"get", "got", "gotten"}, {"give", "gave", "given"}, {"go", "went", "gone"}, {"hear", "heard", "heard"}, {"help", "", ""},
    {"hide", "hid", "hidden"}, {"hold", "held", "held"}, {"hope", "", ""}, {"imagine", "", ""}, {"indicate", "", ""}, {"intend", "", ""},
    {"introduce", "", ""}, {"investigate", "", ""}, {"involve", "", ""}, {"keep", "kept", "kept"}, {"learn", "", ""}, {"leave", "left", "left"},
    {"let", "let", "let"}, {"like", "", ""}, {"listen", "", ""}, {"look", "", ""}, {"lose", "lost", "lost"}, {"maintain", "", ""},
    {"mean", "meant", "meant"}, {"meet", "met", "met"}, {"mention", "", ""}, {"miss", "", ""}, {"move", "", ""}, {"note", "", ""},
    {"notice", "", ""}, {"observe", "", ""}, {"obtain", "", ""}, {"offer", "", ""}, {"open", "", ""}, {"operate", "", ""}, {"organize", "", ""},
    {"pass", "", ""}, {"pay", "paid", "paid"}, {"perform", "", ""}, {"place", "", ""}, {"play", "", ""}, {"possess", "", ""}, {"predict", "", ""},
    {"prepare", "", ""}, {"present", "", ""}, {"promote", "", ""}, {"prove", "", ""}, {"pull", "", ""}, {"purchase", "", ""}, {"push", "", ""},
    {"put", "put", "put"}, {"reach", "", ""}, {"read", "read", "read"}, {"realize", "", ""}, {"receive", "", ""}, {"recognize", "", ""},
    {"reflect", "", ""}, {"refuse", "", ""}, {"remain", "", ""}, {"remember", "", ""}, {"remove", "", ""}, {"replace", "", ""},
    {"report", "", ""}, {"respond", "", ""}, {"return", "", ""}, {"reveal", "", ""}, {"rise", "rose", "risen"}, {"run", "ran", "run"},
    {"save", "", ""}, {"say", "said", "said"}, {"see", "saw", "seen"}, {"seek", "sought", "sought"}, {"seem", "", ""}, {"sell", "sold", "sold"},
    {"send", "sent", "sent"}, {"set", "set", "set"}, {"share", "", ""}, {"show", "showed", "shown"}, {"sit", "sat", "sat"},
    {"sleep", "slept", "slept"}, {"solve", "", ""}, {"speak", "spoke", "spoken"}, {"spend", "spent", "spent"}, {"stand", "stood", "stood"},
    {"start", "", ""}, {"stay", "", ""}, {"stem", "", ""}, {"suffer", "", ""}, {"suggest", "", ""}, {"take", "took", "taken"},
    {"talk", "", ""}, {"teach", "taught", "taught"}, {"tell", "told", "told"}, {"tend", "", ""}, {"test", "", ""}, {"think", "thought", "thought"},
    {"throw", "threw", "thrown"}, {"train", "", ""}, {"try", "", ""}, {"turn", "", ""}, {"understand", "understood", "understood"},
    {"vary", "", ""}, {"visit", "", ""}, {"wait", "", ""}, {"walk", "", ""}, {"want", "", ""}, {"watch", "", ""}, {"wear", "wore", "worn"},
    {"wish", "", ""}, {"wonder", "", ""}, {"worry", "", ""}, {"rank", "", ""}, {"settle", "", ""}, {"reside", "", ""}, {"carry", "", ""},
    {"provide", "", ""}, {"supply", "", ""}, {"deliver", "", ""}, {"improve", "", ""}, {"manage", "", ""}, {"shape", "", ""},
    {"head", "", ""}, {"chair", "", ""}, {"direct", "", ""}, {"allow", "", ""}, {"tend", "", ""}, {"seem", "", ""}, {"focus", "", ""},
    {"aim", "", ""}, {"face", "", ""}, {"hit", "hit", "hit"}, {"hurt", "hurt", "hurt"}, {"lie", "lay", "lain"}, {"fly", "flew", "flown"},
    {"ride", "rode", "ridden"}, {"spread", "spread", "spread"}, {"grant", "", ""}, {"view", "", ""}, {"limit", "", ""}, {"select", "", ""},
    {"mark", "", ""}, {"study", "", ""}, {"achieve", "", ""}, {"evolve", "", ""}, {"adapt", "", ""}, {"survive", "", ""}, {"attract", "", ""},
    {"recommend", "", ""}, {"remind", "", ""}, {"enable", "", ""}, {"exhibit", "", ""}, {"undergo", "underwent", "undergone"},
    {"accompany", "", ""}, {"contribute", "", ""}, {"engage", "", ""}, {"establish", "", ""}, {"face", "", ""}, {"handle", "", ""}};
// Relational nouns: "X is the capital of Y" (capital_of), "X is a type of Y" (is_a), "X is the author of Y" (wrote).
struct NounRel { const char* noun; uint16_t rel; bool rev; };  // rev: Y rel X ("X is the result of Y": Y causes X)
const NounRel kNounRels[] = {
    {"capital", R_CAPITAL_OF, false}, {"part", R_PART_OF, false},       {"member", R_MEMBER_OF, false}, {"type", R_IS_A, false},
    {"kind", R_IS_A, false},          {"form", R_IS_A, false},          {"sort", R_IS_A, false},       {"species", R_IS_A, false},
    {"variety", R_IS_A, false},       {"example", R_IS_A, false},       {"branch", R_PART_OF, false},  {"subset", R_PART_OF, false},
    {"class", R_IS_A, false},         {"genus", R_IS_A, false},         {"founder", R_FOUNDED, false}, {"co-founder", R_FOUNDED, false},
    {"author", R_WROTE, false},       {"writer", R_WROTE, false},       {"creator", R_CREATED, false}, {"inventor", R_INVENTED, false},
    {"discoverer", R_DISCOVERED, false}, {"architect", R_DESIGNED, false}, {"designer", R_DESIGNED, false}, {"son", R_CHILD_OF, false},
    {"daughter", R_CHILD_OF, false},  {"child", R_CHILD_OF, false},     {"father", R_PARENT_OF, false}, {"mother", R_PARENT_OF, false},
    {"parent", R_PARENT_OF, false},   {"wife", R_SPOUSE_OF, false},     {"husband", R_SPOUSE_OF, false}, {"spouse", R_SPOUSE_OF, false},
    {"president", R_LEADER_OF, false}, {"leader", R_LEADER_OF, false},  {"head", R_LEADER_OF, false},  {"king", R_LEADER_OF, false},
    {"queen", R_LEADER_OF, false},    {"ruler", R_LEADER_OF, false},    {"emperor", R_LEADER_OF, false}, {"chairman", R_LEADER_OF, false},
    {"director", R_LEADER_OF, false}, {"governor", R_LEADER_OF, false}, {"mayor", R_LEADER_OF, false}, {"chief", R_LEADER_OF, false},
    {"ceo", R_LEADER_OF, false},      {"seat", R_SEAT_OF, false},       {"cause", R_CAUSES, false},
    {"result", R_CAUSES, true},       {"consequence", R_CAUSES, true},  {"product", R_PRODUCES, true}, {"home", R_LIVES_IN, true},
    {"birthplace", R_BORN_IN, true},  {"component", R_PART_OF, false},  {"element", R_PART_OF, false}, {"unit", R_PART_OF, false},
    {"subsidiary", R_PART_OF, false}, {"division", R_PART_OF, false},   {"province", R_PART_OF, false}, {"region", R_PART_OF, false},
    {"state", R_PART_OF, false},      {"county", R_PART_OF, false},     {"district", R_PART_OF, false}, {"suburb", R_PART_OF, false},
    {"tributary", R_FLOWS_INTO, false}, {"symptom", R_CAUSES, true},    {"student", R_STUDIED_AT, false}, {"graduate", R_STUDIED_AT, false},
    {"professor", R_WORKS_FOR, false}, {"employee", R_WORKS_FOR, false}, {"subspecies", R_IS_A, false}, {"relative", R_NONE, false},
};

const char* const kDets[] = {"a", "an", "the", "this", "that", "these", "those", "its", "their", "his", "her", "our", "your", "my",
                             "some", "many", "most", "all", "each", "every", "any", "no", "several", "few", "both", "either",
                             "neither", "such", "another", "other", "much", "more", "less", "whose", "certain", "various", "numerous"};
const char* const kPreps[] = {"of", "in", "on", "at", "by", "for", "with", "from", "into", "onto", "over", "under", "between", "among",
                              "through", "during", "about", "after", "before", "since", "until", "within", "without", "across",
                              "along", "around", "against", "toward", "towards", "upon", "near", "behind", "beyond", "via", "per",
                              "like", "as", "throughout", "beneath", "below", "above", "inside", "outside", "despite", "except",
                              "including", "via", "amongst", "unlike", "off", "out", "up", "down"};
const char* const kProns[] = {"it", "they", "he", "she", "we", "you", "i", "them", "him", "us", "me", "one", "ones", "itself",
                              "themselves", "himself", "herself", "something", "anything", "everything", "nothing", "someone",
                              "anyone", "everyone", "nobody", "somebody", "everybody", "what", "whatever", "whoever",
                              "ours", "theirs", "yours", "hers"};  // "Ours is a dynamic world", "Paris is ours": an owner, not a name
const char* const kConjs[] = {"and", "or", "but", "nor", "yet", "so", "because", "although", "though", "while", "whereas", "if",
                              "unless", "when", "whenever", "once", "as", "since", "than", "whether"};
const char* const kWh[] = {"which", "who", "whom", "where", "that", "why", "how"};
const char* const kAdvs[] = {"also", "often", "usually", "generally", "typically", "still", "already", "very", "only", "just", "even",
                             "mainly", "mostly", "primarily", "largely", "always", "sometimes", "now", "then", "once", "later",
                             "first", "originally", "eventually", "finally", "further", "again", "too", "almost", "nearly", "about",
                             "approximately", "roughly", "around", "currently", "recently", "once", "commonly", "frequently",
                             "rarely", "seldom", "especially", "particularly", "naturally", "actually", "really", "quite", "rather",
                             "so", "thus", "therefore", "however", "instead", "together", "directly", "indirectly", "subsequently",
                             "previously", "initially", "officially", "formally", "widely", "best", "well", "far", "much",
                             "historically", "traditionally", "possibly", "probably", "perhaps", "likely", "certainly", "allegedly",
                             "reportedly", "eventually", "soon", "ever", "here", "there", "today", "yesterday", "tomorrow", "indeed", "moreover",
                             "furthermore", "hence", "nevertheless", "nonetheless", "meanwhile", "otherwise", "besides", "anyway",
                             "earlier", "later", "afterwards", "nowadays", "overall", "alternatively", "additionally"};
const char* const kVague[] = {"thing", "way", "lot", "number", "amount", "example", "case", "fact", "time", "year", "day", "people",
                              "one", "other", "use", "matter", "issue", "idea", "question", "reason", "aspect", "level", "point",
                              "something", "anything", "everything", "nothing", "someone", "kind", "type", "part", "form", "sort",
                              "variety", "range", "set", "group", "series", "lot", "bit", "piece", "deal", "majority", "minority",
                              "rest", "half", "end", "beginning", "start", "side", "top", "bottom", "front", "back", "area",
                              "place", "person", "man", "woman", "work", "word", "name", "term", "lack", "need", "result",
                              "addition", "fact", "order", "means", "process", "role", "effect", "change", "difference", "number",
                              "information", "content", "page", "article", "chapter", "section", "list", "table", "figure",
                              "site", "website", "click", "link", "today", "week", "month", "hour", "minute", "moment", "age",
                              "period", "era", "century", "decade", "stage", "step", "phase", "aim", "goal", "purpose", "focus",
                              "subject", "topic", "study", "research", "report", "paper", "book", "author", "reader", "user",
                              "member", "team", "staff", "student", "child", "kid", "parent", "family", "friend", "everyone",
                              "anyone", "someone", "everybody", "somebody", "nobody", "others", "use", "help", "support",
                              // a thing named only against another: what it is the exception to, the substitute for
                              "exception", "alternative", "substitute", "counterpart", "equivalent", "opposite", "consequence",
                              "precursor", "prerequisite"};
// Modifiers dropped from a concept's name: they qualify, they do not name ("the largest river" is a river).
const char* const kQualifiers[] = {"large", "small", "big", "little", "great", "important", "different", "many", "much", "other",
                                   "such", "new", "old", "good", "bad", "best", "better", "main", "major", "minor", "key", "certain",
                                   "various", "several", "own", "same", "whole", "entire", "particular", "specific", "common",
                                   "general", "special", "real", "true", "high", "low", "long", "short", "first", "last", "next",
                                   "few", "more", "most", "less", "least", "very", "only", "possible", "likely", "simple", "basic",
                                   "overall", "total", "full", "single", "early", "late", "recent", "current", "present", "past",
                                   "future", "modern", "significant", "serious", "huge", "vast", "tiny", "wide", "narrow", "strong",
                                   "weak", "famous", "well-known", "popular", "typical", "usual", "unique", "similar", "various",
                                   "additional", "further", "certain", "known", "called", "so-called", "original", "following",
                                   "above", "below", "previous", "second", "third", "fourth", "fifth", "one", "two", "three", "four",
                                   "five", "six", "seven", "eight", "nine", "ten", "hundred", "thousand", "million", "billion",
                                   "nearly", "almost", "about", "approximately", "average", "estimated", "largest", "smallest",
                                   "biggest", "highest", "lowest", "longest", "oldest", "newest", "greatest", "most", "least",
                                   "primary", "secondary", "potential", "actual", "chief", "leading", "principal", "prominent"};
const char* const kMonths[] = {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october",
                               "november", "december"};
struct NumWord { const char* w; double v; };
const NumWord kNumWords[] = {{"one", 1},     {"two", 2},      {"three", 3},     {"four", 4},     {"five", 5},     {"six", 6},
                             {"seven", 7},   {"eight", 8},    {"nine", 9},      {"ten", 10},     {"eleven", 11},  {"twelve", 12},
                             {"thirteen", 13}, {"fourteen", 14}, {"fifteen", 15}, {"sixteen", 16}, {"seventeen", 17},
                             {"eighteen", 18}, {"nineteen", 19}, {"twenty", 20}, {"thirty", 30},   {"forty", 40},   {"fifty", 50},
                             {"sixty", 60},  {"seventy", 70}, {"eighty", 80},   {"ninety", 90},  {"hundred", 100}, {"dozen", 12}};
struct UnitWord { const char* w; const char* unit; double f; };  // f: to the unit (km and kilometres are km)
const UnitWord kUnitWords[] = {
    {"km", "km", 1},          {"kilometer", "km", 1},     {"kilometre", "km", 1},   {"kilometers", "km", 1},  {"kilometres", "km", 1},
    {"m", "m", 1},            {"meter", "m", 1},          {"metre", "m", 1},        {"meters", "m", 1},       {"metres", "m", 1},
    {"cm", "cm", 1},          {"centimeter", "cm", 1},    {"centimetre", "cm", 1},  {"centimeters", "cm", 1}, {"centimetres", "cm", 1},
    {"mm", "mm", 1},          {"millimeter", "mm", 1},    {"millimeters", "mm", 1}, {"millimetres", "mm", 1}, {"mi", "mi", 1},
    {"mile", "mi", 1},        {"miles", "mi", 1},         {"ft", "ft", 1},          {"foot", "ft", 1},        {"feet", "ft", 1},
    {"inch", "in", 1},        {"inches", "in", 1},        {"kg", "kg", 1},          {"kilogram", "kg", 1},    {"kilograms", "kg", 1},
    {"g", "g", 1},            {"gram", "g", 1},           {"grams", "g", 1},        {"mg", "mg", 1},          {"milligrams", "mg", 1},
    {"lb", "lb", 1},          {"lbs", "lb", 1},           {"pound", "lb", 1},       {"pounds", "lb", 1},      {"ton", "t", 1},
    {"tons", "t", 1},         {"tonnes", "t", 1},         {"tonne", "t", 1},        {"km2", "km2", 1},        {"km²", "km2", 1},
    {"hectares", "ha", 1},    {"hectare", "ha", 1},       {"acres", "acre", 1},     {"acre", "acre", 1},      {"°c", "c", 1},
    {"celsius", "c", 1},      {"°f", "f", 1},             {"fahrenheit", "f", 1},   {"kelvin", "k", 1},       {"mph", "mph", 1},
    {"km/h", "km/h", 1},      {"kph", "km/h", 1},         {"years", "year", 1},     {"year", "year", 1},      {"months", "month", 1},
    {"weeks", "week", 1},     {"days", "day", 1},         {"hours", "hour", 1},     {"minutes", "minute", 1}, {"seconds", "second", 1},
    {"liters", "l", 1},       {"litres", "l", 1},         {"liter", "l", 1},        {"gallons", "gal", 1},    {"percent", "percent", 1},
    {"per cent", "percent", 1}, {"%", "percent", 1},      {"people", "person", 1},  {"inhabitants", "person", 1}, {"residents", "person", 1},
    {"watts", "w", 1},        {"kilowatts", "kw", 1},     {"megawatts", "mw", 1},   {"calories", "kcal", 1},  {"hz", "hz", 1},
    {"hertz", "hz", 1},       {"light-years", "ly", 1},   {"light years", "ly", 1}, {"dollars", "usd", 1},    {"euros", "eur", 1},
};

// Lookups built once, before main (namespace scope: no lock).
struct Lex {
  std::unordered_map<std::string, uint8_t> tag;                   // closed-class words
  struct VF { uint16_t spec; uint8_t forms; };
  std::unordered_map<std::string, std::vector<VF>> verbs;         // a form -> its verbs (indexes into specs)
  std::vector<VerbSpec> specs;                                     // kVerbs, then kOtherVerbs not in it
  std::unordered_map<std::string, const NounRel*> nounrel;
  std::unordered_set<std::string> vague, qual, adv;
  std::unordered_map<std::string, double> numw;
  std::unordered_map<std::string, std::pair<const char*, double>> unitw;
  Lex() {
    for (auto w : kDets) tag[w] = T_DET;
    for (auto w : kPreps) tag[w] = T_PREP;
    for (auto w : kProns) tag[w] = T_PRON;
    for (auto w : kConjs) if (!tag.count(w)) tag[w] = T_CONJ;
    for (auto w : kWh) tag[w] = T_WH;
    for (auto w : {"is", "are", "was", "were", "be", "been", "being", "am", "'s", "isn't", "aren't", "wasn't", "weren't"}) tag[w] = T_BE;
    for (auto w : {"has", "have", "had", "having"}) tag[w] = T_HAVE;
    for (auto w : {"do", "does", "did", "don't", "doesn't", "didn't"}) tag[w] = T_DO;
    for (auto w : {"can", "could", "may", "might", "must", "shall", "should", "will", "would", "cannot", "can't", "won't", "wouldn't",
                   "couldn't", "shouldn't"}) tag[w] = T_MODAL;
    for (auto w : {"not", "never", "n't"}) tag[w] = T_NEG;
    tag["to"] = T_TO;
    tag["there"] = T_THERE;
    for (auto w : kAdvs) adv.insert(w);
    for (auto w : kVague) vague.insert(w);
    for (auto w : kQualifiers) qual.insert(w);
    for (auto& n : kNumWords) numw[n.w] = n.v;
    for (auto& u : kUnitWords) unitw[u.w] = {u.unit, u.f};
    for (auto& n : kNounRels) nounrel[n.noun] = &n;
    std::unordered_set<std::string> lemmas;
    for (auto& v : kVerbs) { specs.push_back(v); lemmas.insert(v.lemma); }
    for (auto& o : kOtherVerbs) if (lemmas.insert(o[0]).second) specs.push_back({o[0], o[1], o[2], R_NONE, ""});
    for (uint16_t i = 0; i < specs.size(); i++) {
      const VerbSpec& v = specs[i];
      const std::string l = v.lemma;
      auto add = [&](const std::string& f, uint8_t forms) {
        auto& vs = verbs[f];
        for (auto& x : vs) if (x.spec == i) { x.forms |= forms; return; }
        vs.push_back({i, forms});
      };
      add(l, F_BASE);
      // 3rd person singular
      std::string s;
      const char last = l.back();
      if (last == 'y' && l.size() > 1 && !strchr("aeiou", l[l.size() - 2])) s = l.substr(0, l.size() - 1) + "ies";
      else if (last == 's' || last == 'x' || last == 'z' || (l.size() > 1 && (l.substr(l.size() - 2) == "ch" || l.substr(l.size() - 2) == "sh"))) s = l + "es";
      else s = l + "s";
      add(s, F_S);
      // regular past and participle
      std::string ed;
      if (last == 'e') ed = l + "d";
      else if (last == 'y' && l.size() > 1 && !strchr("aeiou", l[l.size() - 2])) ed = l.substr(0, l.size() - 1) + "ied";
      else if (l == "control" || l == "travel" || l == "label") ed = l + "led";
      else if (l == "stop" || l == "plan" || l == "drop" || l == "ship" || l == "prefer" || l == "occur" || l == "refer" || l == "admit" ||
               l == "commit" || l == "submit" || l == "permit" || l == "transmit" || l == "emit" || l == "omit") ed = l + l.back() + "ed";
      else ed = l + "ed";
      add(*v.past ? std::string(v.past) : ed, F_PAST);
      add(*v.pp ? std::string(v.pp) : ed, F_PP);
      // gerund
      std::string ing;
      if (last == 'e' && l != "be" && l.size() > 2 && l[l.size() - 2] != 'e') ing = l.substr(0, l.size() - 1) + "ing";
      else if (ed.size() > l.size() + 2 && ed[l.size()] == l.back() && l.back() != 'e' && ed.compare(ed.size() - 2, 2, "ed") == 0 && ed[l.size() - 1] == ed[l.size()]) ing = l + l.back() + "ing";
      else ing = l + "ing";
      add(ing, F_ING);
    }
  }
};
const Lex kLex;

// ---------------------------------------------------------------- tokens
struct Tok {
  std::string w, lo;   // as written; lowercased
  uint32_t a = 0, b = 0;  // span in the sentence's text
  uint8_t t = T_WORD;
  bool cap = false, num = false;
  double v = 0;        // a number's value
};
bool word_byte(unsigned char c) { return isalnum(c) || c == '-' || c == '\'' || c >= 0x80 || c == '.' || c == ',' || c == '%' || c == '/' || c == '&'; }
// Typographic quotes (U+2018/2019/201C/201D) and dashes (U+2013/2014) are punctuation; ’ inside a word is an apostrophe.
bool typo(const std::string& s, size_t i, size_t& n) {
  if (i + 3 <= s.size() && (unsigned char)s[i] == 0xE2 && (unsigned char)s[i + 1] == 0x80) {
    const unsigned char c = (unsigned char)s[i + 2];
    if (c == 0x93 || c == 0x94 || c == 0x98 || c == 0x99 || c == 0x9C || c == 0x9D || c == 0xA6) { n = 3; return true; }
  }
  return false;
}
std::string lower(const std::string& s) { std::string o = s; for (auto& c : o) c = (char)tolower((unsigned char)c); return o; }
bool parse_number(const std::string& w, double& v) {
  // 1,234 / 1,234.5 / 12.5 / 1.2e3 not taken; a leading $ or a trailing % is taken off by the caller
  if (w.empty() || !isdigit((unsigned char)w[0])) return false;
  std::string d;
  for (size_t i = 0; i < w.size(); i++) {
    const char c = w[i];
    if (isdigit((unsigned char)c)) d += c;
    else if (c == ',' && i + 3 < w.size() + 1 && i + 3 <= w.size() && isdigit((unsigned char)w[i + 1]) && isdigit((unsigned char)w[i + 2]) && isdigit((unsigned char)w[i + 3]) && (i + 4 == w.size() || !isdigit((unsigned char)w[i + 4]))) continue;
    else if (c == '.' && i + 1 < w.size() && isdigit((unsigned char)w[i + 1]) && d.find('.') == std::string::npos) d += c;
    else return false;
  }
  v = atof(d.c_str());
  return true;
}
std::vector<Tok> tokenize(const std::string& s) {
  std::vector<Tok> out;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = (unsigned char)s[i];
    size_t n = 0;
    if (isspace(c)) { i++; continue; }
    if (typo(s, i, n) && !(n == 3 && (unsigned char)s[i + 2] == 0x99 && i > 0 && isalpha((unsigned char)s[i - 1]) && i + 3 < s.size() && isalpha((unsigned char)s[i + 3]))) {
      Tok t; t.w = s.substr(i, n); t.lo = t.w; t.a = (uint32_t)i; t.b = (uint32_t)(i + n); t.t = T_PUNCT;
      out.push_back(t); i += n; continue;
    }
    if (!word_byte(c) || c == '.' || c == ',' || c == '/' || c == '&' || c == '-' || c == '\'') {
      Tok t; t.w = s.substr(i, 1); t.lo = t.w; t.a = (uint32_t)i; t.b = (uint32_t)i + 1; t.t = T_PUNCT;
      out.push_back(t); i++; continue;
    }
    size_t j = i;
    while (j < s.size()) {
      size_t m = 0;
      if (typo(s, j, m)) {
        if ((unsigned char)s[j + 2] == 0x99 && j > i && isalpha((unsigned char)s[j - 1]) && j + 3 < s.size() && isalpha((unsigned char)s[j + 3])) { j += 3; continue; }
        break;
      }
      const unsigned char d = (unsigned char)s[j];
      if (!word_byte(d)) break;
      // a span of two years ("1867-1934") is three tokens
      if (d == '-' && j - i == 4 && j + 5 <= s.size() && std::all_of(s.begin() + i, s.begin() + j, [](char x) { return isdigit((unsigned char)x); }) &&
          std::all_of(s.begin() + j + 1, s.begin() + j + 5, [](char x) { return isdigit((unsigned char)x); }) && (j + 5 == s.size() || !isalnum((unsigned char)s[j + 5])))
        break;
      // , . / & inside a word only between digits or letters ("1,234", "U.S.", "km/h", "AT&T")
      if (d == ',' || d == '.' || d == '/' || d == '&') {
        const bool next = j + 1 < s.size() && isalnum((unsigned char)s[j + 1]);
        const bool prev = j > i && isalnum((unsigned char)s[j - 1]);
        if (d == '.' && prev && j + 1 < s.size() && (isupper((unsigned char)s[j + 1]) || (j + 1 < s.size() && s[j + 1] == ' ')) && j - i <= 2 && isupper((unsigned char)s[i])) {
          j++;  // an initial or an abbreviation's dot: "U.S." "J."
          continue;
        }
        if (!(prev && next) || (d == ',' && !isdigit((unsigned char)s[j - 1]))) break;
      }
      j++;
    }
    std::string w = s.substr(i, j - i);
    // trailing apostrophes and hyphens are punctuation
    while (w.size() > 1 && (w.back() == '-' || w.back() == '\'')) { w.pop_back(); j--; }
    Tok t; t.w = w; t.lo = lower(w); t.a = (uint32_t)i; t.b = (uint32_t)j;
    t.cap = isupper((unsigned char)w[0]) != 0;
    std::string nw = t.lo;
    if (!nw.empty() && nw.back() == '%') nw.pop_back();
    if (!nw.empty() && nw[0] == '$') nw.erase(0, 1);
    double v;
    if (parse_number(nw, v)) { t.num = true; t.v = v; t.t = T_NUM; }
    // "n't" contracted: "doesn't" -> do + not
    out.push_back(t);
    i = j;
  }
  for (auto& t : out) {
    if (t.t == T_PUNCT || t.t == T_NUM) continue;
    auto it = kLex.tag.find(t.lo);
    if (it != kLex.tag.end()) t.t = it->second;
    else if (kLex.numw.count(t.lo)) { t.t = T_NUM; t.num = true; t.v = kLex.numw.at(t.lo); }
    else if (kLex.adv.count(t.lo) || (t.lo.size() > 4 && t.lo.compare(t.lo.size() - 2, 2, "ly") == 0 && (!t.cap || &t == &out[0]) &&
                                      !kLex.verbs.count(t.lo) && t.lo != "family" && t.lo != "supply" && t.lo != "assembly" &&
                                      t.lo != "butterfly" && t.lo != "italy" && t.lo != "july" && t.lo != "ally" && t.lo != "jelly" &&
                                      t.lo != "lily" && t.lo != "belly" && t.lo != "rally" && t.lo != "monopoly" && t.lo != "anomaly"))
      t.t = T_ADV;
    else if (kLex.verbs.count(t.lo)) t.t = T_VERB;
    if (t.lo.size() > 3 && t.lo.compare(t.lo.size() - 3, 3, "n't") == 0) t.t = t.t == T_BE ? T_BE : t.t == T_MODAL ? T_MODAL : T_DO;
  }
  return out;
}

// ---------------------------------------------------------------- sentences
struct Sent { uint32_t a, b, line; };
bool abbrev_before(const std::string& s, size_t dot) {
  size_t a = dot;
  while (a > 0 && isalpha((unsigned char)s[a - 1])) a--;
  const std::string w = lower(s.substr(a, dot - a));
  static const char* const ab[] = {"mr", "mrs", "ms", "dr", "prof", "st", "sr", "jr", "vs", "etc", "e.g", "i.e", "fig", "no", "vol",
                                   "inc", "ltd", "co", "corp", "mt", "ft", "gen", "col", "capt", "lt", "sgt", "rev", "hon", "approx",
                                   "jan", "feb", "mar", "apr", "jun", "jul", "aug", "sep", "sept", "oct", "nov", "dec", "ca", "c",
                                   "al", "u.s", "u.k", "a.d", "b.c", "p", "pp", "ed", "eds", "est", "dept", "univ"};
  if (w.size() == 1 && a > 0 && (s[a - 1] == ' ' || s[a - 1] == '.') && isupper((unsigned char)s[a])) return true;  // an initial
  for (auto x : ab) if (w == x) return true;
  return false;
}
std::vector<Sent> sentences(const std::string& s) {
  std::vector<Sent> out;
  uint32_t start = 0, line = 1, start_line = 1;
  auto emit = [&](size_t end) {
    size_t a = start, b = end;
    while (a < b && isspace((unsigned char)s[a])) { if (s[a] == '\n') start_line++; a++; }
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    if (b > a) out.push_back({(uint32_t)a, (uint32_t)b, start_line});
  };
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    if (c == '\n') {
      // a line feed ends a sentence when the line is a heading, a list item or a table row (no end mark), or a blank line follows
      const bool blank = i + 1 < s.size() && s[i + 1] == '\n';
      size_t p = i;
      while (p > start && isspace((unsigned char)s[p - 1])) p--;
      const bool mark = p > start && strchr(".!?:;", s[p - 1]);
      if (blank || !mark || true) { emit(i); start = (uint32_t)i + 1; start_line = line + 1; }
      line++;
      continue;
    }
    if ((c == '.' || c == '!' || c == '?') && i + 1 < s.size() && (s[i + 1] == ' ' || s[i + 1] == '"' || s[i + 1] == ')')) {
      if (c == '.' && abbrev_before(s, i)) continue;
      size_t j = i + 1;
      while (j < s.size() && (s[j] == '"' || s[j] == ')' || s[j] == '\'')) j++;
      while (j < s.size() && s[j] == ' ') j++;
      if (j < s.size() && s[j] != '\n' && !(isupper((unsigned char)s[j]) || isdigit((unsigned char)s[j]) || s[j] == '"' || s[j] == '(' ||
                                            (unsigned char)s[j] >= 0x80)) continue;
      emit(i + 1);
      start = (uint32_t)i + 1; start_line = line;
    }
  }
  emit(s.size());
  return out;
}

// ---------------------------------------------------------------- names
// (made before main: a function-local static is guarded by a lock the first time it is read)
const std::unordered_map<std::string, const char*> kIrregularPlurals = {
    {"children", "child"}, {"men", "man"}, {"women", "woman"}, {"teeth", "tooth"}, {"feet", "foot"}, {"mice", "mouse"},
    {"geese", "goose"}, {"people", "person"}, {"leaves", "leaf"}, {"lives", "life"}, {"wolves", "wolf"}, {"knives", "knife"},
    {"wives", "wife"}, {"halves", "half"}, {"shelves", "shelf"}, {"calves", "calf"}, {"hooves", "hoof"}, {"loaves", "loaf"},
    {"thieves", "thief"}, {"selves", "self"}, {"elves", "elf"}, {"scarves", "scarf"}, {"criteria", "criterion"},
    {"phenomena", "phenomenon"}, {"bacteria", "bacterium"}, {"fungi", "fungus"}, {"nuclei", "nucleus"}, {"cacti", "cactus"},
    {"stimuli", "stimulus"}, {"alumni", "alumnus"}, {"radii", "radius"}, {"foci", "focus"}, {"syllabi", "syllabus"},
    {"larvae", "larva"}, {"algae", "alga"}, {"vertebrae", "vertebra"}, {"formulae", "formula"}, {"antennae", "antenna"},
    {"indices", "index"}, {"matrices", "matrix"}, {"appendices", "appendix"}, {"vertices", "vertex"}, {"strata", "stratum"},
    {"spectra", "spectrum"}, {"genera", "genus"}, {"taxa", "taxon"}, {"oxen", "ox"}, {"dice", "die"},
    // -uses, -ases, -oses, -yses, -eses, -ises: the singular ends in -us, -as, -is
    {"viruses", "virus"}, {"buses", "bus"}, {"bonuses", "bonus"}, {"campuses", "campus"}, {"censuses", "census"},
    {"statuses", "status"}, {"choruses", "chorus"}, {"sinuses", "sinus"}, {"fetuses", "fetus"}, {"geniuses", "genius"},
    {"octopuses", "octopus"}, {"cactuses", "cactus"}, {"circuses", "circus"}, {"walruses", "walrus"}, {"lotuses", "lotus"},
    {"surpluses", "surplus"}, {"funguses", "fungus"}, {"apparatuses", "apparatus"}, {"gases", "gas"}, {"biases", "bias"}, {"atlases", "atlas"},
    {"canvases", "canvas"}, {"aliases", "alias"}, {"lenses", "lens"}, {"analyses", "analysis"}, {"diagnoses", "diagnosis"},
    {"prognoses", "prognosis"}, {"hypotheses", "hypothesis"}, {"theses", "thesis"}, {"syntheses", "synthesis"},
    {"crises", "crisis"}, {"oases", "oasis"}, {"neuroses", "neurosis"}, {"psychoses", "psychosis"},
    {"parentheses", "parenthesis"}, {"emphases", "emphasis"}, {"axes", "axis"},
    // -oes
    {"heroes", "hero"}, {"potatoes", "potato"}, {"tomatoes", "tomato"}, {"echoes", "echo"}, {"volcanoes", "volcano"},
    {"mosquitoes", "mosquito"}, {"tornadoes", "tornado"}, {"torpedoes", "torpedo"}, {"vetoes", "veto"}, {"cargoes", "cargo"},
    {"embargoes", "embargo"}, {"mangoes", "mango"}, {"buffaloes", "buffalo"}, {"dominoes", "domino"},
    // -ies of a word in -ie
    {"movies", "movie"}, {"cookies", "cookie"}, {"calories", "calorie"}, {"zombies", "zombie"}, {"prairies", "prairie"},
    {"rookies", "rookie"}, {"ties", "tie"}, {"pies", "pie"}, {"lies", "lie"}, {"dies", "die"},
    // -zes of a word in -z
    {"kolkhozes", "kolkhoz"}, {"sovkhozes", "sovkhoz"}, {"waltzes", "waltz"}, {"topazes", "topaz"},
    // -ches of a word in -che
    {"aches", "ache"}, {"headaches", "headache"}, {"toothaches", "toothache"}, {"stomachaches", "stomachache"}, {"backaches", "backache"},
    {"earaches", "earache"}, {"heartaches", "heartache"}, {"caches", "cache"}, {"niches", "niche"}, {"avalanches", "avalanche"},
    {"moustaches", "moustache"}, {"mustaches", "mustache"}, {"psyches", "psyche"}, {"quiches", "quiche"}};
const std::unordered_set<std::string> kNoPluralWords = {
    "species", "series", "news", "means", "physics", "mathematics", "economics", "politics", "genetics", "ethics", "electronics",
    "linguistics", "statistics", "athletics", "gymnastics", "diabetes", "measles", "mumps", "rabies", "herpes", "analysis", "basis",
    "crisis", "thesis", "hypothesis", "diagnosis", "synthesis", "photosynthesis", "osmosis", "mitosis", "meiosis", "tuberculosis",
    "status", "virus", "bus", "gas", "bias", "atlas", "canvas", "census", "corpus", "focus", "genus", "bonus", "campus", "chaos",
    "cosmos", "ethos", "glass", "class", "grass", "mass", "process", "success", "access", "address", "business", "illness",
    "stress", "loss", "boss", "moss", "cross", "dress", "press", "progress", "congress", "is", "this", "its", "was", "has",
    "always", "perhaps", "whereas", "towards", "afterwards", "alias", "iris", "pelvis", "tennis", "lens", "us", "plus", "minus",
    "versus", "previous", "various", "famous", "serious", "clothes", "goods", "headquarters", "scissors",
    "trousers", "jeans", "outskirts", "surroundings", "belongings"};
std::string singular(const std::string& w) {
  const auto ir = kIrregularPlurals.find(w);
  if (ir != kIrregularPlurals.end()) return ir->second;
  const size_t n = w.size();
  if (n <= 3) return w;
  if (kNoPluralWords.count(w)) return w;
  if (n > 3 && w.compare(n - 3, 3, "ies") == 0) return w.substr(0, n - 3) + "y";
  if (n > 4 && (w.compare(n - 4, 4, "ches") == 0 || w.compare(n - 4, 4, "shes") == 0 || w.compare(n - 4, 4, "sses") == 0 ||
                w.compare(n - 4, 4, "xes") == 0)) return w.substr(0, n - 2);
  if (n > 4 && w.compare(n - 4, 4, "zzes") == 0) return w.substr(0, n - 3);  // "quizzes"; "sizes", "prizes" lose only the s
  if (w.compare(n - 3, 3, "xes") == 0) return w.substr(0, n - 2);
  if (w.back() == 's' && w[n - 2] != 's' && w[n - 2] != 'u' && w[n - 2] != 'i') return w.substr(0, n - 1);
  return w;
}
bool letters_word(const std::string& w) {
  int letters = 0;
  for (unsigned char c : w) {
    if (isalpha(c) || c >= 0x80) letters++;
    else if (!(c == '-' || c == '\'' || c == '.' || isdigit(c) || c == '&')) return false;
  }
  return letters >= 1;
}
// A noun phrase: tokens [a, b) of a clause; its name, the kind of name, its head, and its determiner.
struct NP {
  int a = -1, b = -1;
  std::string name, head, det;  // det: the first determiner ("a", "the", "these", ...), "" for none
  uint8_t ntype = N_CONCEPT;
  bool pron = false, vague = false, plural = false, qual = false, adjlike = false, adj = false;  // adj: the head is an adjective
  bool ambiguous = false;  // a sentence's first word alone, capitalized, which the text writes nowhere else: a name or a kind's word
  bool poss = false;       // owned by a name before it ("Pasteur's father", "India's economy"): one particular thing
  bool lead_qual = false;  // a qualifier before the words, among the determiners or as the first word ("every other language",
                           // "Best disease", "such languages"): some things of the kind, or one named after something
  int first = -1, words = 0;  // the first word after the determiners, and how many words from it to the end
  std::string as_written;  // when ambiguous: the word as written
  std::string role;        // a proper name's role written right before it ("astronauts Rick Mastracchio", "Judges Brett Kavanaugh")
};
// A word that marks its owner ("Pasteur's", "India’s").
bool possessive(const std::string& w) {
  return (w.size() > 2 && w.compare(w.size() - 2, 2, "'s") == 0) || (w.size() > 4 && w.compare(w.size() - 4, 4, "\xE2\x80\x99s") == 0);
}
// "not only", "not just", "not merely": the sentence says more, not less ("Christianity was not just a religion").
const std::unordered_set<std::string>& adjectives();
// -ing words that before a noun say what kind of thing it is, never a verb with the noun as its object: the verb takes no
// object ("living things", "emerging markets", "existing laws", "flowering plants"), or the word only describes ("interesting
// people"). A verb that takes one ("are growing plants", "are leading teams", "are developing vaccines") may be either, and
// the sentence does not say which.
// (made before main: a function-local static is guarded by a lock the first time it is read)
const std::unordered_set<std::string> kParticipleAdjectiveWords = {
    "living", "existing", "emerging", "rising", "thriving", "booming", "dying", "flowering", "ongoing", "underlying", "outstanding",
    "aging", "ageing", "migrating", "remaining", "evolving", "flourishing", "prevailing", "neighbouring", "neighboring", "upcoming",
    "lasting", "long-lasting", "far-reaching", "lingering", "recurring", "occurring", "nesting", "sleeping", "reigning",
    "interesting", "exciting", "amazing", "surprising", "boring", "charming", "fascinating", "rewarding", "inspiring", "striking"};
const std::unordered_set<std::string> kParticipleAdjectivePrefixWords = {"re", "co", "pre", "un", "over", "under", "out", "mis", "dis", "de",
                                                       "non", "counter", "inter", "sub", "super", "cross", "up", "down"};
bool participle_adjective(const std::string& lo) {
  const std::unordered_set<std::string>& s = kParticipleAdjectiveWords;
  if (s.count(lo) || adjectives().count(lo)) return true;
  // a compound ("light-absorbing", "self-governing", "life-threatening") holds what the verb acts on before its hyphen, so
  // the noun after it is not its object; a verb's prefix ("re-reading", "co-authoring", "over-fishing") is no such part
  const size_t h = lo.find('-');
  if (h == std::string::npos || h == 0) return false;
  const std::unordered_set<std::string>& prefix = kParticipleAdjectivePrefixWords;
  return !prefix.count(lo.substr(0, h));
}
bool limiter(const std::string& lo) {
  return lo == "only" || lo == "just" || lo == "merely" || lo == "simply" || lo == "solely" || lo == "exclusively" || lo == "purely";
}
// What the text being read writes capitalized inside a sentence, and what in lower case: whether a word that starts a sentence
// is a name ("Hardy was a child prodigy", when the text says "Hardy" elsewhere and never "hardy"). Set by extract() for the
// text it reads (one per thread).
struct Caps { std::unordered_set<std::string> upper, lower; };
thread_local const Caps* t_caps = nullptr;
// Heads that name nothing on their own, with or without modifiers ("a wonderful addition", "a critical feature").
const char* const kWeakHeads[] = {"addition", "feature", "gift", "indication", "foundation", "responsibility", "couple", "way", "thing",
                                  "lot", "deal", "matter", "issue", "question", "aspect", "reason", "option", "choice", "chance",
                                  "opportunity", "problem", "solution", "factor", "measure", "step", "tool", "resource", "concern",
                                  "challenge", "priority", "consideration", "benefit", "advantage", "disadvantage", "contributor",
                                  "favorite", "favourite", "must", "success", "failure", "mistake", "situation", "condition",
                                  "approach", "method", "strategy", "practice", "experience", "activity", "event", "case", "example",
                                  "instance", "sign", "signal", "symbol", "reminder", "testament", "tribute", "part", "piece", "kind",
                                  "type", "sort", "form", "variety", "number", "amount", "set", "group", "range", "series", "member",
                                  "one", "ones", "thing", "stuff", "person", "people", "someone", "something", "place", "area", "time",
                                  "year", "day", "period", "result", "effect", "outcome", "consequence", "goal", "aim", "purpose",
                                  "focus", "key", "end", "rest", "majority", "minority", "half", "share", "portion", "percent",
                                  "percentage", "total", "level", "degree", "extent", "rate", "role", "function", "use", "need",
                                  "source", "cause", "subject", "topic", "word", "term", "name", "idea", "concept", "notion", "view",
                                  "point", "fact", "truth", "answer", "list", "table", "figure", "page", "site", "website", "article",
                                  "post", "blog", "video", "story", "book", "paper", "report", "study", "research", "review", "possibility", "target",
                                  "staple", "ground", "grounds", "connection", "candidate", "alternative", "basis", "aspect", "element"};
// (made before main: a function-local static is guarded by a lock the first time it is read)
const std::unordered_set<std::string> kWeakHeadsWords(std::begin(kWeakHeads), std::end(kWeakHeads));
const std::unordered_set<std::string>& weak_heads() {
  const std::unordered_set<std::string>& s = kWeakHeadsWords;
  return s;
}
// Adjectives that are never the head of a name ("a slow and low growing plant": "slow" names nothing).
const char* const kAdjs[] = {
    "able", "absent", "abstract", "academic", "accurate", "active", "actual", "additional", "adequate", "advanced", "afraid", "aggressive",
    "alive", "alone", "ancient", "angry", "annual", "anxious", "apparent", "appropriate", "available", "aware", "awful", "bad", "basic",
    "beautiful", "big", "bitter", "black", "white", "red", "blue", "green", "yellow", "brown", "gray", "grey", "pink", "purple", "blind",
    "bold", "brief", "bright", "brilliant", "broad", "busy", "calm", "capable", "careful", "central", "certain", "cheap", "chronic",
    "civil", "classic", "clean", "clear", "clinical", "close", "cold", "comfortable", "commercial", "common", "competitive", "complete",
    "complex", "comprehensive", "conscious", "considerable", "consistent", "constant", "contemporary", "conventional", "cool", "correct",
    "critical", "crucial", "cultural", "curious", "current", "daily", "dangerous", "dark", "dead", "dear", "deep", "democratic", "dense",
    "dependent", "different", "difficult", "digital", "direct", "dirty", "distinct", "domestic", "dominant", "double", "dry", "due",
    "dull", "dynamic", "eager", "early", "easy", "economic", "educational", "effective", "efficient", "elderly", "electric", "electrical",
    "electronic", "elegant", "emotional", "empty", "environmental", "equal", "essential", "ethical", "ethnic", "even", "evident", "evil",
    "exact", "excellent", "exciting", "exclusive", "existing", "expensive", "explicit", "external", "extra", "extreme", "fair", "false",
    "familiar", "famous", "fast", "fat", "federal", "fine", "firm", "flat", "flexible", "foreign", "formal", "former", "fortunate", "free",
    "frequent", "fresh", "friendly", "full", "fun", "functional", "fundamental", "funny", "generous", "gentle", "genuine", "global",
    "golden", "good", "gradual", "grand", "great", "guilty", "happy", "hard", "harmful", "healthy", "heavy", "helpful", "hidden", "high",
    "historic", "historical", "holy", "honest", "hot", "huge", "ideal", "identical", "ill", "illegal", "immediate", "immense", "important",
    "impossible", "impressive", "incredible", "independent", "indigenous", "industrial", "inevitable", "informal", "initial", "inner",
    "innocent", "instant", "intellectual", "intelligent", "intense", "interesting", "internal", "international", "invisible", "jealous",
    "joint", "junior", "just", "keen", "large", "late", "lateral", "legal", "legitimate", "likely", "limited", "linear", "literary",
    "little", "lively", "local", "logical", "lonely", "long", "loose", "loud", "low", "loyal", "lucky", "mad", "magnetic", "main", "major",
    "mature", "medical", "mental", "mere", "mild", "minimal", "minor", "mobile", "moderate", "modern", "modest", "moral", "multiple",
    "mutual", "narrow", "national", "natural", "naval", "near", "neat", "necessary", "negative", "nervous", "neutral", "new", "nice",
    "noble", "normal", "notable", "nuclear", "numerous", "obvious", "occasional", "odd", "okay", "old", "open", "operational", "opposite",
    "optimal", "oral", "ordinary", "organic", "original", "other", "overall", "own", "painful", "pale", "parallel", "partial", "particular",
    "passive", "past", "peaceful", "perfect", "permanent", "personal", "physical", "plain", "pleasant", "polite", "political", "poor",
    "popular", "positive", "possible", "powerful", "practical", "precious", "precise", "pregnant", "present", "pretty", "previous",
    "primary", "prime", "private", "productive", "profound", "progressive", "prominent", "proper", "proud", "psychological", "public",
    "pure", "quick", "quiet", "radical", "random", "rapid", "rare", "raw", "ready", "real", "realistic", "reasonable", "recent", "regional",
    "regular", "related", "relevant", "reliable", "religious", "remarkable", "remote", "responsible", "rich", "right", "rigid", "rough",
    "round", "royal", "rural", "sacred", "sad", "safe", "scientific", "secondary", "secret", "secure", "senior", "sensitive", "separate",
    "serious", "severe", "sexual", "shallow", "sharp", "short", "shy", "sick", "significant", "silent", "silly", "similar", "simple",
    "single", "slight", "slow", "small", "smart", "smooth", "social", "soft", "solar", "solid", "sophisticated", "sorry", "special",
    "specific", "spiritual", "stable", "steady", "steep", "sticky", "stiff", "still", "straight", "strange", "strategic", "strict",
    "strong", "structural", "stupid", "subsequent", "substantial", "subtle", "successful", "sudden", "sufficient", "suitable", "super",
    "superior", "sure", "surprising", "sustainable", "sweet", "swift", "symbolic", "technical", "temporary", "terrible", "thick", "thin",
    "tight", "tiny", "total", "tough", "toxic", "traditional", "tropical", "true", "typical", "ugly", "ultimate", "unable", "unclear",
    "unfair", "unique", "universal", "unknown", "unlikely", "unusual", "upper", "urban", "urgent", "useful", "usual", "valid", "valuable",
    "various", "vast", "verbal", "vertical", "viable", "violent", "virtual", "visible", "visual", "vital", "vulnerable", "warm", "weak",
    "wealthy", "weird", "wet", "whole", "wide", "wild", "willing", "wise", "wonderful", "wooden", "worse", "worst", "worth", "wrong",
    "young", "widespread", "sizable", "financial", "legislative", "judicial", "statistical", "nutritional", "medicinal", "economical",
    "environmental", "biological", "chemical-free", "aquatic", "marine", "terrestrial", "mammalian", "genetic", "molecular", "cellular",
    "visual", "spatial", "temporal", "thermal", "acute", "fatal", "lethal", "benign", "malignant", "infectious", "contagious", "edible",
    "poisonous", "venomous", "nocturnal", "diurnal", "extinct", "endangered", "invasive", "abundant", "scarce", "plentiful", "fertile",
    "arid", "humid", "moist", "frozen", "liquid-free", "earlier", "later", "further", "upon", "else", "less", "least", "more", "most",
    // what a description says of a plant, a thing or a work ("a very hardy, deciduous bulb", "a tall, erect herb")
    "hardy", "semi-hardy", "half-hardy", "frost-hardy", "hardier", "robust", "tall", "slender", "hairy", "erect", "glabrous", "compact",
    "fragrant", "showy", "woody", "spiny", "thorny", "deciduous", "semi-deciduous", "self-compatible", "brittle", "ornate",
    "colorless", "colourless", "prolific", "vague", "philosophical", "uncommon", "convenient", "controversial", "continuous",
    "congenital", "contributory", "dismal", "fictitious", "impersonal", "respectable", "uneasy", "decorative",
    "attractive", "beneficial", "beneficent", "ethereal", "heartfelt", "honorable", "acidic", "aerobic", "bacterial", "zoonotic",
    "incidental", "relational", "feudal", "nasty", "impetuous", "younger", "smaller", "tougher", "easier", "safer", "medium-sized",
    "two-valued", "data-driven", "long-lasting", "non-inflammatory"};
// (made before main: a function-local static is guarded by a lock the first time it is read)
const std::unordered_set<std::string> kAdjectivesWords(std::begin(kAdjs), std::end(kAdjs));
const std::unordered_set<std::string>& adjectives() {
  const std::unordered_set<std::string>& s = kAdjectivesWords;
  return s;
}
// A bare word that reads as an adjective or a participle, not a noun ("available", "susceptible", "dangerous", "marketed").
bool adj_like(const std::string& w) {
  static const char* const suf[] = {"ous", "ful", "able", "ible", "less", "ed", "ish"};
  for (auto x : suf) {
    const size_t n = strlen(x);
    if (w.size() > n + 2 && w.compare(w.size() - n, n, x) == 0) {
      if (!strcmp(x, "ed") && (w == "seed" || w == "speed" || w == "need" || w == "breed" || w == "weed" || w == "feed" || w == "bed" || w == "shed" || w == "greed" || w == "creed" || w == "steed")) return false;
      if (!strcmp(x, "able") && (w == "table" || w == "cable" || w == "vegetable" || w == "variable" || w == "constable" || w == "fable" || w == "stable" || w == "timetable")) return false;
      if (!strcmp(x, "ish") && (w == "fish" || w == "dish" || w == "wish" || w == "parish" || w == "radish" || w == "jellyfish" || w == "starfish" || w == "shellfish" || w == "catfish" || w == "goldfish")) return false;
      if (!strcmp(x, "ous") && (w == "nous")) return false;
      return true;
    }
  }
  return false;
}
// A verb form standing where a noun stands: right after a determiner ("the use of", "a change in"), or after a noun before
// "of", be, have or a modal ("energy cost of", "climate change is").
bool verb_as_noun(const std::vector<Tok>& ts, int k, int end, int first) {
  if (ts[k].cap) return false;
  if (k > 0 && ts[k - 1].t == T_DET) return true;
  if (k > first && (ts[k - 1].t == T_WORD) && k + 1 < end) {
    const uint8_t n = ts[k + 1].t;
    return ts[k + 1].lo == "of" || n == T_BE || n == T_HAVE || n == T_MODAL;
  }
  if (k > first && ts[k - 1].t == T_WORD && k + 1 == end) return true;
  return false;
}
// The noun phrase that starts at i: determiners, adverbs, then content words; inside a proper name "of", "the" or "de" between
// capitalized words ("Bank of England", "Gulf of Mexico").
int month_of(const std::string& lo);
// Words that lead into a sentence and are no part of a name after them ("Nearby Kiplin Hall is ...").
const std::unordered_set<std::string> kLeadWords = {"nearby", "today", "yesterday", "tomorrow", "here", "there", "then", "now", "meanwhile",
                                                  "also", "still", "finally", "recently", "currently", "previously", "formerly",
                                                  "originally", "eventually", "later", "earlier", "afterwards", "afterward", "similarly",
                                                  "likewise", "instead", "however", "moreover", "furthermore", "additionally", "next"};
// What a person is, written before the person's name as a title or role ("astronauts Rick Mastracchio", "Judges Brett
// Kavanaugh", "physicist Lise Meitner").
const std::unordered_set<std::string> kPersonRoleWords = {
    "astronaut", "cosmonaut", "judge", "justice", "senator", "governor", "mayor", "president", "professor", "physicist", "chemist",
    "biologist", "scientist", "engineer", "architect", "artist", "painter", "sculptor", "illustrator", "cartoonist", "writer",
    "author", "novelist", "poet", "playwright", "screenwriter", "journalist", "reporter", "blogger", "editor", "photographer",
    "designer", "historian", "philosopher", "economist", "mathematician", "astronomer", "explorer", "inventor", "entrepreneur",
    "businessman", "businesswoman", "industrialist", "coach", "athlete", "footballer", "cyclist", "boxer", "wrestler", "swimmer",
    "soldier", "general", "admiral", "commander", "colonel", "lieutenant", "sergeant", "captain", "pilot", "sailor", "king",
    "queen", "emperor", "empress", "pope", "bishop", "archbishop", "cardinal", "priest", "rabbi", "imam", "monk", "nun",
    "missionary", "minister", "chancellor", "diplomat", "lawyer", "attorney", "prosecutor", "sheriff", "detective", "researcher",
    "scholar", "teacher", "chef", "farmer", "actor", "actress", "singer", "musician", "composer", "conductor", "guitarist",
    "drummer", "pianist", "violinist", "rapper", "dancer", "comedian", "filmmaker", "director", "producer", "surgeon",
    "physician", "psychologist", "psychiatrist", "geologist", "ecologist", "zoologist", "botanist", "anthropologist",
    "archaeologist", "sociologist", "linguist", "theologian", "activist", "campaigner", "politician", "legislator", "lawmaker",
    "congressman", "congresswoman", "commissioner", "spokesman", "spokeswoman", "spokesperson", "worker", "nurse", "doctor"};
const std::unordered_set<std::string> kNameParticleWords = {"del", "de", "la", "le", "von", "van", "da", "di", "du", "des", "der", "den",
                                                            "al", "el", "bin", "ibn", "ap", "y", "dos", "das", "do"};
NP noun_phrase(const std::vector<Tok>& ts, int i, int end) {
  NP np;
  int k = i;
  while (k < end && (ts[k].t == T_DET || (ts[k].t == T_ADV && !(ts[k].cap && k > 0)))) { if (ts[k].t == T_DET && np.det.empty()) np.det = ts[k].lo; k++; }
  if (k < end && ts[k].t == T_PRON) { np.a = i; np.b = k + 1; np.pron = true; np.name = ts[k].lo; return np; }
  const int first = k;
  // "every other language", "such languages"; "practically every town", "almost all cells": not all of the kind
  for (int x = i; x < first; x++)
    if (ts[x].lo == "other" || ts[x].lo == "another" || kLex.qual.count(ts[x].lo) || ts[x].lo == "practically" || ts[x].lo == "almost" ||
        ts[x].lo == "nearly" || ts[x].lo == "virtually")
      np.lead_qual = true;
  int last = -1;
  while (k < end) {
    const Tok& t = ts[k];
    if (t.t == T_WORD) {
      if (!letters_word(t.w)) break;
      last = k; k++;
      continue;
    }
    if (t.t == T_VERB) {
      // a capitalized verb-looking word inside or starting a capitalized run is part of a name ("Rising Sun", "Reading")
      if (t.cap && ((last >= 0 && ts[last].cap) || (k + 1 < end && ts[k + 1].cap && ts[k + 1].t == T_WORD) || (k > 0 && k == first))) { last = k; k++; continue; }
      // a gerund or participle before a noun: "living organisms", "the United States"
      if (k + 1 < end && ts[k + 1].t == T_WORD && letters_word(t.w) && t.lo.size() > 4 &&
          (t.lo.compare(t.lo.size() - 3, 3, "ing") == 0 || t.lo.compare(t.lo.size() - 2, 2, "ed") == 0) && (k == first || (last >= 0 && last == k - 1))) {
        last = k; k++;
        continue;
      }
      if (verb_as_noun(ts, k, end, first)) { last = k; k++; continue; }
      // a base form after a singular noun is not its verb ("carbon block filters", "destination control statement")
      if (!t.cap && last >= 0 && last == k - 1 && ts[last].t == T_WORD && !ts[last].cap && singular(ts[last].lo) == ts[last].lo && k + 1 <= end) {
        uint8_t forms = 0;
        for (auto& x : kLex.verbs.at(t.lo)) forms |= x.forms;
        if ((forms & F_BASE) && !(forms & (F_PAST | F_S | F_PP)) && (k + 1 == end || ts[k + 1].t == T_WORD || ts[k + 1].t == T_PUNCT || ts[k + 1].lo == "of")) { last = k; k++; continue; }
      }
      break;
    }
    // "Joseph May", "Will Smith": a capitalized word read as a modal, right after a name's word, is the name's
    if (t.t == T_MODAL && t.cap && last >= 0 && last == k - 1 && ts[last].cap && ts[last].t == T_WORD) { last = k; k++; continue; }
    if ((t.lo == "of" || t.lo == "the" || t.lo == "for" || t.lo == "on" || kNameParticleWords.count(t.lo)) &&
        last >= 0 && ts[last].cap && k + 1 < end && ts[k + 1].cap && (ts[k + 1].t == T_WORD || ts[k + 1].t == T_VERB) && !t.cap &&
        !month_of(ts[k + 1].lo) &&
        !(last == 0 && singular(ts[0].lo) != ts[0].lo)) {
      if (t.lo == "the" && !(k > 0 && ts[k - 1].lo == "of")) break;
      last = k; k++;
      continue;
    }
    if (t.t == T_NUM && t.num && last >= 0 && ts[last].cap && t.v < 10000 && !(t.v >= 1000 && t.v < 2100) && t.w.find(',') == std::string::npos) { last = k; k++; continue; }  // "Apollo 11"
    break;
  }
  if (last < first) return np;
  np.a = i; np.b = last + 1;
  while (np.b > first && (ts[np.b - 1].lo == "of" || ts[np.b - 1].lo == "the" || ts[np.b - 1].lo == "for" || ts[np.b - 1].lo == "on" ||
                          (!ts[np.b - 1].cap && kNameParticleWords.count(ts[np.b - 1].lo)))) np.b--;
  if (np.b <= first) { np.a = np.b = -1; return np; }
  np.first = first;
  np.words = np.b - first;
  for (int x = first; x < np.b - 1; x++) if (possessive(ts[x].w)) np.poss = true;
  // a participle after a noun starts a reduced relative clause ("an organization dedicated to"): not part of the name
  while (np.b - 1 > first && !ts[np.b - 1].cap && ts[np.b - 1].lo.size() > 4 && ts[np.b - 1].lo.compare(ts[np.b - 1].lo.size() - 2, 2, "ed") == 0 &&
         ts[np.b - 2].t == T_WORD) np.b--;
  // so does one in "-ing" with what it acts on after it ("a position paper analysing the market")
  if (np.b - 1 > first && np.b < end && !ts[np.b - 1].cap && ts[np.b - 1].lo.size() > 5 && ts[np.b - 1].lo.compare(ts[np.b - 1].lo.size() - 3, 3, "ing") == 0 &&
      !participle_adjective(ts[np.b - 1].lo) && ts[np.b - 2].t == T_WORD &&
      (ts[np.b].t == T_DET || ts[np.b].t == T_PRON || ts[np.b].t == T_NUM || ts[np.b].t == T_WORD))
    np.b--;
  for (int x = first; x < np.b - 1; x++) if (kLex.qual.count(ts[x].lo) || (ts[x].lo.size() > 4 && ts[x].lo.compare(ts[x].lo.size() - 3, 3, "est") == 0)) np.qual = true;
  // proper: the run of capitalized words at the end, with a lowercase "of"/"the"/"de" inside it; a sentence's first word
  // capitalized alone may be any word, so it is read as a concept
  int pa = np.b;
  while (pa > first && (ts[pa - 1].cap || ((ts[pa - 1].lo == "of" || ts[pa - 1].lo == "the" || ts[pa - 1].lo == "for" || ts[pa - 1].lo == "on" ||
                                             (!ts[pa - 1].cap && kNameParticleWords.count(ts[pa - 1].lo))) && pa - 2 >= first && ts[pa - 2].cap))) pa--;
  while (pa < np.b && !ts[pa].cap) pa++;
  // a sentence's first word that only leads into it ("Nearby Kiplin Hall", "Today Paris"): no part of the name
  if (pa == 0 && np.b - pa >= 2 && kLeadWords.count(ts[0].lo)) pa++;
  // a role written right before a name, in the plural before names ("Judges Brett Kavanaugh and ...") or in lower case
  // ("astronauts Rick Mastracchio", "English telegraph worker Joseph May"): the role, and the name without it
  if (np.b - pa >= 3 && ts[pa].cap && singular(ts[pa].lo) != ts[pa].lo && kPersonRoleWords.count(singular(ts[pa].lo))) {
    np.role = singular(ts[pa].lo);
    pa++;
  } else if (pa > first && np.b - pa >= 1 && !ts[pa - 1].cap && ts[pa - 1].t == T_WORD && kPersonRoleWords.count(singular(ts[pa - 1].lo))) {
    np.role = singular(ts[pa - 1].lo);
    if (pa - 2 >= first && !ts[pa - 2].cap && ts[pa - 2].t == T_WORD && !kLex.qual.count(ts[pa - 2].lo) && !adjectives().count(ts[pa - 2].lo) &&
        letters_word(ts[pa - 2].lo) && singular(ts[pa - 2].lo) == ts[pa - 2].lo)
      np.role = ts[pa - 2].lo + " " + np.role;
  }
  const int nproper = np.b - pa;
  const bool sentence_first = pa == 0 || (ts[pa - 1].t == T_PUNCT && (ts[pa - 1].w == "\"" || ts[pa - 1].w == "(" || ts[pa - 1].w == ":"));
  bool named_elsewhere = false, unknown_first = false;
  if (nproper == 1 && sentence_first) {
    const std::string& lo = ts[pa].lo;
    const bool up = t_caps && t_caps->upper.count(lo), low = t_caps && t_caps->lower.count(lo);
    named_elsewhere = up && !low;
    unknown_first = !up && !low;
    int letters = 0;
    bool upper_only = true;
    for (unsigned char c : ts[pa].w) if (isalpha(c)) { letters++; if (islower(c)) upper_only = false; }
    // in capitals only, or with a capital inside ("EADIS", "CMYK", "WikiLeaks", "iRecord"): a name as written
    bool inner = false;
    for (size_t x = 1; x < ts[pa].w.size(); x++) if (isupper((unsigned char)ts[pa].w[x]) && islower((unsigned char)ts[pa].w[x - 1])) inner = true;
    if ((upper_only && letters >= 2) || inner) { named_elsewhere = true; unknown_first = false; }
  }
  if (nproper >= 1 && (!(nproper == 1 && sentence_first) || named_elsewhere)) {
    // more than one capitalized word right before a lowercase head is a heading run into a sentence: no name
    int from = std::max(pa, np.b - 5);
    std::string n;
    for (int x = from; x < np.b; x++) { if (!n.empty()) n += ' '; n += ts[x].w; }
    // all capitals of more than 5 letters is shouting, not a name
    bool shout = true;
    int letters = 0;
    for (unsigned char c : n) if (isalpha(c)) { letters++; if (islower(c)) shout = false; }
    if (shout && letters > 5 && n.find(' ') != std::string::npos) { np.a = np.b = -1; return np; }
    np.ntype = N_PROPER;
    np.name = n;
    np.head = ts[np.b - 1].lo;
  } else {
    // a concept: the head and at most two modifiers before it, qualifiers dropped
    std::vector<std::string> ws;
    int caps = 0;
    for (int x = np.b - 1; x >= first && ws.size() < 3; x--) {
      const std::string& lo = ts[x].lo;
      if (ts[x].t != T_WORD && ts[x].t != T_VERB) break;
      if (kLex.qual.count(lo) || (lo.size() > 4 && lo.compare(lo.size() - 3, 3, "est") == 0 && x != np.b - 1)) break;
      if (!letters_word(lo) || lo.find('.') != std::string::npos) break;
      if (ts[x].cap && !(x == 0)) caps++;
      ws.push_back(lo);
    }
    if (ws.empty() || caps >= 2) { np.a = np.b = -1; return np; }
    std::reverse(ws.begin(), ws.end());
    np.plural = ws.back() != singular(ws.back());
    ws.back() = singular(ws.back());
    std::string n;
    for (auto& w : ws) { if (!n.empty()) n += ' '; n += w; }
    np.name = n;
    np.head = ws.back();
    np.ntype = N_CONCEPT;
    np.ambiguous = unknown_first && ws.size() == 1 && np.det.empty() && !np.plural;
    if (np.ambiguous) np.as_written = ts[np.b - 1].w;
    np.adjlike = adj_like(np.head);
    // "a sequence-less, part-less unity": a word in "-less" is an adjective cut from its noun, never a noun
    np.adj = adjectives().count(np.head) > 0 || (np.head.size() > 6 && np.head.compare(np.head.size() - 4, 4, "less") == 0);
    np.vague = kLex.vague.count(np.head) > 0 || weak_heads().count(np.head) > 0 || np.head.size() < 2 || np.adj;
  }
  return np;
}

// ---------------------------------------------------------------- numbers and dates
int month_of(const std::string& lo) {
  for (int m = 0; m < 12; m++) if (lo == kMonths[m] || (lo.size() >= 3 && strncmp(lo.c_str(), kMonths[m], 3) == 0 && lo.size() <= 4 && lo != "may" && lo != "mar")) return m + 1;
  if (lo == "may") return 5;
  return 0;
}
bool year_tok(const Tok& t, int32_t& y) {
  if (!t.num || t.w.find('.') != std::string::npos || t.w.find(',') != std::string::npos) return false;
  if (t.v >= 1000 && t.v <= 2099 && t.w.size() == 4) { y = (int32_t)t.v; return true; }
  return false;
}
// A date at i ("1876", "July 4, 1776", "4 July 1776", "in the 1870s" not), its year/month/day and the tokens it took.
int date_at(const std::vector<Tok>& ts, int i, int end, Arg& d) {
  if (i >= end) return 0;
  int32_t y;
  if (year_tok(ts[i], y)) {
    d.kind = A_DATE; d.year = y;
    if (i + 1 < end && (ts[i + 1].lo == "bc" || ts[i + 1].lo == "bce" || ts[i + 1].lo == "b.c")) { d.year = -y; return 2; }
    return 1;
  }
  const int m = month_of(ts[i].lo);
  if (m && ts[i].cap) {
    int k = i + 1;
    int day = 0;
    if (k < end && ts[k].num && ts[k].v >= 1 && ts[k].v <= 31 && ts[k].w.size() <= 2) { day = (int)ts[k].v; k++; if (k < end && ts[k].w == ",") k++; }
    if (k < end && year_tok(ts[k], y)) { d.kind = A_DATE; d.year = y; d.month = (uint8_t)m; d.day = (uint8_t)day; return k - i + 1; }
    return 0;
  }
  if (ts[i].num && ts[i].v >= 1 && ts[i].v <= 31 && i + 2 < end && month_of(ts[i + 1].lo) && ts[i + 1].cap && year_tok(ts[i + 2], y)) {
    d.kind = A_DATE; d.year = y; d.month = (uint8_t)month_of(ts[i + 1].lo); d.day = (uint8_t)ts[i].v; return 3;
  }
  return 0;
}
// A number with its unit at i ("4,000 km", "6,650 kilometres", "73.8 sq mi", "15 million people", "about 20%"): the tokens it took.
int value_at(const std::vector<Tok>& ts, int i, int end, Arg& v) {
  if (i >= end || !ts[i].num) return 0;
  double x = ts[i].v;
  int k = i + 1;
  if (ts[i].w.back() == '%') { v.kind = A_VALUE; v.value = x; v.unit = unit_code("percent"); return 1; }
  while (k < end && (ts[k].lo == "million" || ts[k].lo == "billion" || ts[k].lo == "thousand" || ts[k].lo == "hundred" || ts[k].lo == "trillion")) {
    x *= ts[k].lo == "million" ? 1e6 : ts[k].lo == "billion" ? 1e9 : ts[k].lo == "thousand" ? 1e3 : ts[k].lo == "trillion" ? 1e12 : 100;
    k++;
  }
  if (k < end && ts[k].w == "%") { v.kind = A_VALUE; v.value = x; v.unit = unit_code("percent"); return k - i + 1; }
  // square units
  if (k + 1 < end && (ts[k].lo == "square" || ts[k].lo == "sq")) {
    const std::string u = ts[k + 1].lo;
    const char* code = u == "km" || u == "kilometers" || u == "kilometres" ? "km2" : u == "mi" || u == "miles" ? "mi2" : u == "meters" || u == "metres" || u == "m" ? "m2" : u == "feet" || u == "ft" ? "ft2" : nullptr;
    if (code) { v.kind = A_VALUE; v.value = x; v.unit = unit_code(code); return k - i + 2; }
  }
  if (k < end) {
    auto it = kLex.unitw.find(ts[k].lo);
    if (it != kLex.unitw.end()) { v.kind = A_VALUE; v.value = x * it->second.second; v.unit = unit_code(it->second.first); return k - i + 1; }
  }
  v.kind = A_VALUE; v.value = x; v.unit = 0;
  return k - i;
}

// ---------------------------------------------------------------- clauses
struct Clause { int a, b; };
// The verb group at i: auxiliaries, negation, adverbs, then the main verb (or be/have as the main verb).
struct VG { int a = -1, b = -1, verb = -1; uint16_t spec = UINT16_MAX; uint8_t form = 0; bool be = false, have = false, passive = false, neg = false, hedged = false, main_be = false, main_have = false;
            bool future = false; };  // future: "will be", "would be", "should be", "must be": what is to be or ought to be
VG verb_group(const std::vector<Tok>& ts, int i, int end, bool singular_subject) {
  VG g;
  int k = i;
  bool saw_be = false, saw_have = false, aux = false;
  g.a = i;
  while (k < end) {
    const Tok& t = ts[k];
    if (t.t == T_MODAL) { if (t.lo == "may" || t.lo == "might" || t.lo == "could" || t.lo == "can") g.hedged = true; else if (t.lo != "cannot" && t.lo != "can't" && t.lo != "couldn't") g.future = true; if (t.lo == "cannot" || t.lo == "can't" || t.lo.find("n't") != std::string::npos) g.neg = true; aux = true; k++; continue; }
    if (t.t == T_DO) { aux = true; if (t.lo.find("n't") != std::string::npos) g.neg = true; k++; continue; }
    if (t.t == T_NEG) { if (!(k + 1 < end && limiter(ts[k + 1].lo))) g.neg = true; k++; if (k < end && limiter(ts[k].lo)) k++; continue; }
    if (t.t == T_ADV && !t.cap) { k++; continue; }
    if (t.t == T_BE) { saw_be = true; if (t.lo.find("n't") != std::string::npos) g.neg = true; g.verb = k; k++; continue; }
    if (t.t == T_HAVE) { saw_have = true; g.verb = k; k++; continue; }
    if (t.t == T_VERB && !t.cap && saw_be && participle_adjective(t.lo) && k + 1 < end && ts[k + 1].t == T_WORD) break;  // "are living things": be and an adjective
    if (t.t == T_VERB && !t.cap) {
      const auto& vs = kLex.verbs.at(t.lo);
      // the form: after be, a participle is passive and a gerund progressive; after have, a participle is perfect
      uint8_t forms = 0;
      for (auto& x : vs) forms |= x.forms;
      if (saw_be && (forms & F_PP)) { g.passive = true; g.form = F_PP; }
      else if (saw_be && (forms & F_ING)) g.form = F_ING;
      else if (saw_have && (forms & F_PP)) g.form = F_PP;
      else if ((forms & F_PP) && !(forms & (F_PAST | F_S | F_BASE))) break;  // "the strata known as": a participle, no finite verb
      else if (forms & (F_S | F_PAST)) g.form = forms & F_PAST ? F_PAST : F_S;
      else if (forms & F_BASE) {
        // a base form with no auxiliary agrees only with a plural subject: after a singular one it is a noun, not the verb
        if (singular_subject && !aux && !saw_be && !saw_have) break;
        g.form = F_BASE;
      }
      else if (forms & F_ING) { break; }  // a bare gerund is not a finite verb
      else g.form = forms;
      g.verb = k; g.spec = vs[0].spec;
      // two verbs share a form ("found": find's past, found's base): prefer the one with that form
      for (auto& x : vs) if (x.forms & g.form) { g.spec = x.spec; break; }
      // "founded" is found; "found in" is find
      g.b = k + 1;
      g.be = saw_be; g.have = saw_have;
      return g;
    }
    if (t.t == T_TO && saw_be) break;
    break;
  }
  if (g.verb >= 0 && (saw_be || saw_have)) {
    g.b = g.verb + 1;
    g.be = saw_be; g.have = saw_have;
    g.main_be = ts[g.verb].t == T_BE; g.main_have = ts[g.verb].t == T_HAVE;
    return g;
  }
  g.verb = -1;
  return g;
}
uint16_t prep_rel(const VerbSpec& v, const std::string& prep, bool& rev) {
  rev = false;
  const char* p = v.preps;
  while (*p) {
    const char* colon = strchr(p, ':');
    const char* comma = strchr(p, ',');
    if (!colon) break;
    const std::string pr(p, colon - p);
    const std::string rel(colon + 1, comma ? comma - colon - 1 : strlen(colon + 1));
    if (pr == prep) {
      if (rel == "caused_by") { rev = true; return R_CAUSES; }
      return rel_code(rel);
    }
    if (!comma) break;
    p = comma + 1;
  }
  return R_NONE;
}

// Kinds of place: "X is a city in Y" puts X in Y; "X is a captain in Y" does not.
// (made before main: a function-local static is guarded by a lock the first time it is read)
const std::unordered_set<std::string> kPlaceHeadWords = {
    "city", "town", "village", "hamlet", "river", "lake", "mountain", "county", "region", "state", "country", "island", "building",
    "school", "university", "park", "museum", "restaurant", "community", "neighborhood", "neighbourhood", "district", "province",
    "municipality", "port", "capital", "suburb", "borough", "valley", "desert", "forest", "sea", "bay", "peninsula", "church",
    "cathedral", "temple", "castle", "bridge", "station", "airport", "hospital", "college", "library", "hotel", "street", "road",
    "range", "volcano", "canyon", "glacier", "reservoir", "dam", "canal", "harbor", "harbour", "palace", "monastery", "mosque",
    "fort", "fortress", "stadium", "theater", "theatre", "zoo", "garden", "beach", "coast", "cape", "strait", "gulf", "archipelago",
    "parish", "commune", "township", "settlement", "metropolis", "megacity", "prefecture", "territory", "nation", "republic",
    "kingdom", "empire", "emirate", "state", "plateau", "plain", "hill", "peak", "ridge", "creek", "stream", "waterfall", "falls",
    "spring", "cave", "mine", "factory", "plant", "mill", "farm", "ranch", "estate", "mansion", "house", "tower", "monument",
    "memorial", "cemetery", "site", "ruin", "city-state", "oasis", "marsh", "swamp", "wetland", "lagoon", "fjord", "headland"};
bool place_head(const std::string& h) {
  const std::unordered_set<std::string>& s = kPlaceHeadWords;
  return s.count(h) > 0;
}
// Relations that name an event or a tie of a named thing: one end must be a proper name ("Bell invented the telephone"), else
// the fact is about an unnamed one ("researchers developed a method").
bool needs_proper(uint16_t r) {
  switch (r) {
    case R_FOUNDED: case R_WROTE: case R_CREATED: case R_INVENTED: case R_DISCOVERED: case R_BUILT: case R_DESIGNED: case R_DEVELOPED:
    case R_WORKS_FOR: case R_STUDIED_AT: case R_WON: case R_DEFEATED: case R_LEADER_OF: case R_MEMBER_OF: case R_SPOUSE_OF:
    case R_CHILD_OF: case R_PARENT_OF: case R_BORN_IN: case R_DIED_IN: case R_NAMED_AFTER: case R_CAPITAL_OF: case R_SEAT_OF:
    case R_LOCATED_IN: case R_BORDERS: case R_FLOWS_INTO: case R_SAME_AS: case R_BORN: case R_DIED: case R_ORBITS:
      return true;
    default: return false;
  }
}
// Determiners that point back into the text or pick some of a kind: the sentence is not a statement about the kind or the name.
bool deictic(const std::string& d) {
  static const char* const ds[] = {"this", "that", "these", "those", "its", "their", "his", "her", "our", "your", "my", "some", "many",
                                   "several", "few", "both", "either", "neither", "such", "another", "other", "any", "no", "whose",
                                   "certain", "various", "numerous", "more", "less", "much"};
  for (auto x : ds) if (d == x) return true;
  return false;
}

// (made before main: a function-local static is guarded by a lock the first time it is read)
const std::unordered_set<std::string> kRoleHeadWords = {
    "threat", "danger", "menace", "scourge", "nuisance", "burden", "blessing", "curse", "attempt", "effort", "introduction",
    "incentive", "inspiration", "motivation", "riddle", "mystery", "miracle", "marvel", "wonder", "disgrace", "shame",
    "achievement", "accomplishment", "milestone", "hallmark", "cornerstone", "pillar", "backbone", "lifeline", "lifeblood",
    "obstacle", "hindrance", "impediment", "handicap", "liability", "treasure", "legacy", "reflection", "manifestation",
    "prerequisite", "requirement", "necessity", "ingredient", "constituent", "determinant", "predictor", "indicator",
    "byproduct", "by-product", "contribution", "nightmare", "joke", "luxury", "pleasure", "delight", "boon", "bane", "godsend",
    "privilege", "relief", "mediator", "asset"};
const std::unordered_set<std::string> kMassGenusWords = {
    // matter
    "substance", "material", "chemical", "compound", "element", "mineral", "metal", "metalloid", "nonmetal", "alloy", "gas",
    "liquid", "fluid", "solid", "powder", "crystal", "salt", "acid", "base", "alkali", "sugar", "saccharide", "carbohydrate",
    "starch", "fat", "lipid", "oil", "wax", "protein", "peptide", "polypeptide", "enzyme", "hormone", "molecule", "macromolecule",
    "polymer", "monomer", "fiber", "fibre", "plastic", "resin", "gum", "rubber", "dye", "pigment", "colorant", "paint", "ink",
    "glue", "adhesive", "cement", "glass", "ceramic", "fabric", "textile", "wood", "hardwood", "softwood", "timber", "leather",
    "solvent", "fuel", "explosive", "propellant", "lubricant", "coolant", "refrigerant", "detergent", "soap", "abrasive",
    "fertilizer", "fertiliser", "pesticide", "insecticide", "herbicide", "fungicide", "poison", "toxin", "venom", "ion",
    "isotope", "nucleotide", "alcohol", "ester", "ether", "ketone", "aldehyde", "amine", "alkaloid", "flavonoid", "terpene",
    "polyphenol", "glycoside", "steroid", "sterol", "mixture", "suspension", "colloid", "emulsion", "gel", "foam", "aerosol",
    "vapor", "vapour", "plasma", "rock", "stone", "gemstone", "gem", "ore", "clay", "soil", "sediment", "tissue", "organ",
    "secretion", "membrane", "gland", "medium",
    // food and drink
    "food", "beverage", "drink", "liquor", "wine", "beer", "tea", "coffee", "juice", "milk", "cheese", "bread", "pasta",
    "noodle", "dish", "meal", "snack", "dessert", "sauce", "condiment", "seasoning", "spice", "herb", "grain", "cereal",
    "flour", "crop", "vegetable", "fruit", "nut", "legume", "seed", "berry", "meat", "fish", "poultry", "sweetener",
    "preservative", "additive", "emulsifier", "thickener", "stabilizer", "flavoring", "flavouring",
    // drugs and what they do
    "drug", "medicine", "medication", "remedy", "treatment", "therapy", "vaccine", "antibiotic", "antiviral", "antifungal",
    "antiseptic", "disinfectant", "antihistamine", "antidepressant", "anticoagulant", "antioxidant", "analgesic", "painkiller",
    "anesthetic", "anaesthetic", "stimulant", "depressant", "sedative", "opioid", "opiate", "narcotic", "hallucinogen",
    "supplement", "vitamin", "nutrient", "adaptogen", "probiotic", "prebiotic", "laxative", "diuretic", "inhibitor", "blocker",
    "antagonist", "agonist", "ligand", "receptor", "neurotransmitter", "transmitter", "catalyst", "reagent", "electrolyte",
    "conductor", "insulator", "semiconductor", "allergen", "irritant", "carcinogen", "mutagen", "teratogen", "pollutant",
    "contaminant",
    // living things named as a mass
    "plant", "tree", "shrub", "bush", "vine", "flower", "grass", "weed", "fern", "moss", "lichen", "succulent", "perennial",
    "fungus", "mushroom", "mold", "mould", "yeast", "bacterium", "virus", "microbe", "microorganism", "pathogen", "parasite",
    "alga", "seaweed", "tuber",
    // conditions
    "disease", "illness", "disorder", "syndrome", "infection", "inflammation", "cancer", "tumor", "tumour", "carcinoma",
    "melanoma", "lymphoma", "sarcoma", "glioma", "leukemia", "leukaemia", "fever", "allergy", "injury", "deficiency", "defect",
    "addiction", "phobia", "disability", "ailment", "complication", "malformation", "lesion",
    // states of mind and body, traits
    "emotion", "feeling", "mood", "sensation", "state", "behavior", "behaviour", "trait", "quality", "virtue", "vice", "value",
    "property", "skill", "ability", "capacity", "faculty", "habit", "instinct", "reflex", "attitude", "disposition",
    "temperament", "sentiment",
    // processes, acts and wrongs
    "process", "reaction", "response", "mechanism", "phenomenon", "procedure", "technique", "operation", "surgery", "ritual",
    "ceremony", "custom", "tradition", "sin", "crime", "offense", "offence", "felony", "misdemeanor", "misdemeanour", "violation",
    "abuse", "tactic", "fallacy", "bias", "heuristic", "force", "energy", "radiation", "wave", "particle", "quantity",
    // activities, fields and systems
    "sport", "game", "exercise", "hobby", "pastime", "recreation", "craft", "discipline", "profession", "occupation", "trade",
    "industry", "technology", "science", "branch", "subfield", "theory", "doctrine", "philosophy", "ideology",
    "belief", "religion", "faith", "movement", "style", "genre", "music", "dance", "literature", "poetry", "verse", "dialect",
    "system", "framework", "principle", "right", "policy", "protocol", "standard", "algorithm", "software", "notation",
    "currency", "diet", "cuisine", "field", "subdiscipline", "methodology", "pathology", "hypothesis", "sacrament", "rite",
    "career", "service", "punishment", "penalty", "tax", "tariff", "sector", "institution", "transaction", "act", "action",
    "task", "cult", "product", "commodity", "platform", "symptom", "characteristic", "attribute", "variable", "parameter",
    "vector", "scalar", "impairment", "mutation", "polymorphism", "color", "colour", "flavor", "flavour",
    // living things named by their kinds' names ("Bluefin tuna is a long-lived species", "Calico scale is an insect")
    "species", "subspecies", "breed", "cultivar", "strain", "hybrid", "taxon", "genus", "insect", "bird", "mammal", "reptile",
    "amphibian", "mollusk", "mollusc", "crustacean", "arachnid", "spider", "worm", "nematode", "beetle", "moth", "butterfly",
    "bee", "wasp", "ant", "snake", "lizard", "frog", "turtle", "duck", "rodent", "whale", "dolphin", "shark", "primate",
    "monkey", "ape", "carnivore", "herbivore", "omnivore", "predator", "pest", "dinosaur", "invertebrate", "vertebrate",
    "protozoan", "protist", "amoeba", "bacillus", "bulb", "sedge", "orchid", "lily", "cactus", "palm", "conifer", "evergreen",
    "climber", "creeper", "groundcover", "epiphyte", "shrublet", "subshrub", "bryophyte", "cell", "organelle", "gene",
    // matter by its chemistry
    "antibody", "agent", "radionuclide", "nuclide", "radioisotope", "atom", "cation", "anion", "oxide", "hydroxide", "phosphate",
    "sulfate", "sulphate", "carbonate", "nitrate", "chloride", "diamine", "thiol", "oxidant", "oxidizer", "toxicant", "cofactor",
    "co-factor", "substrate", "modulator", "enhancer", "emitter", "acceptor", "donor", "regulator", "pyrimidine", "purine",
    "pentose", "hexose", "carotenoid", "glucocorticoid", "extract", "distillate", "blend", "coating", "deposit", "impurity",
    "steak", "porridge", "pancake", "paste", "jelly", "soup", "stew", "cake", "pastry", "candy", "confection", "gear", "matrix",
    "filament", "nucleus", "contract", "relation", "reducer", "antibacterial", "antimicrobial", "vow", "novel", "precept",
    "disruptor", "pathway", "prefix", "suffix", "mode"};
const std::unordered_set<std::string> kArtClassWords = {"martial", "visual", "performing", "decorative", "fine", "folk", "graphic",
                                                  "culinary", "liberal", "healing", "plastic", "applied", "textile", "literary",
                                                  "dramatic", "rock", "cave", "body", "digital", "conceptual", "abstract"};
const std::unordered_set<std::string> kNameGenusWords = {
    "country", "nation", "state", "republic", "kingdom", "empire", "city", "town", "village", "capital", "island", "region",
    "province", "county", "district", "territory", "continent", "river", "lake", "mountain", "sea", "ocean", "port", "seaport",
    "language", "tongue", "company", "corporation", "firm", "brand", "operator", "bookmaker", "sportsbook", "casino", "website",
    "organization", "organisation", "university", "college", "club", "team", "band", "party", "church", "god", "goddess",
    "deity", "king", "queen", "emperor", "president", "leader", "author", "writer", "poet", "artist", "painter", "composer",
    "philosopher", "scientist", "player", "character", "hero", "saint", "prophet", "officer", "prefect", "owner", "film",
    "movie", "album", "song", "poem", "journal", "magazine", "newspaper", "festival", "holiday",
    // persons ("Putin is a canny politician", "Hume was also a historian")
    "ruler", "soldier", "general", "priest", "bishop", "monk", "nun", "teacher", "farmer", "merchant", "lawyer", "judge", "doctor",
    "engineer", "architect", "inventor", "explorer", "sailor", "singer", "actor", "actress", "dancer", "director", "producer",
    "founder", "thinker", "reformer", "warrior", "traveller", "traveler", "father", "mother", "son", "daughter", "wife",
    "husband", "brother", "sister"};
// Heads that say what a thing is like, said of anything: figures, never kinds.
const std::unordered_set<std::string> kFigureHeadWords = {
    "dance", "journey", "roller coaster", "rollercoaster", "minefield", "maze", "labyrinth", "puzzle", "jigsaw", "marathon",
    "battlefield", "battleground", "playground", "goldmine", "gold mine", "melting pot", "hotbed", "breeding ground", "powerhouse",
    "treasure trove", "double-edged sword", "game changer", "game-changer", "wake-up call", "balancing act", "juggling act",
    "lottery", "gamble", "rollercoaster ride", "uphill battle", "two-way street", "slippery slope", "work in progress", "magnet",
    "beacon", "catalyst", "springboard", "launchpad", "stepping stone", "linchpin", "lynchpin", "bedrock", "hub", "heartbeat"};
// Heads that, with "to", "for", "into" or "of" after them, say what a thing leads to or opens: a figure ("the key to
// success", "a vehicle for change", "a window into the past", "a recipe for disaster").
const std::unordered_set<std::string> kFigureTowardHeadWords = {
    "vehicle", "key", "gateway", "window", "door", "doorway", "passport", "ticket", "recipe", "roadmap", "blueprint", "bridge",
    "path", "pathway", "road", "route", "avenue", "engine", "lens", "mirror", "seed", "root", "fuel", "weapon", "tool"};
const std::unordered_set<std::string> kRolePersonWords = {
    "leader", "player", "follower", "reformer", "facilitator", "enabler", "customer", "client", "user", "buyer", "seller", "patron",
    "sponsor", "partner", "ally", "enemy", "foe", "rival", "competitor", "friend", "neighbor", "neighbour", "guest", "host",
    "victim", "beneficiary", "recipient", "advocate", "champion", "defender", "servant", "slave", "master", "guardian",
    "steward", "keeper", "gatekeeper", "caretaker", "provider", "contributor", "participant", "stakeholder", "learner",
    "pioneer", "forerunner", "pawn", "puppet", "ambassador", "witness", "spectator", "bystander", "target", "culprit",
    "accomplice", "fool", "idiot", "genius", "hero", "heroine", "villain", "coward", "sinner", "outsider", "stranger",
    "newcomer", "role player", "consumer"};
const std::unordered_set<std::string> kStageWordWords = {"adult", "larva", "larvae", "nymph", "pupa", "pupae", "imago", "juvenile",
                                                  "male", "female", "hatchling", "fledgling", "instar"};
const std::unordered_set<std::string> kClauseWordWords = {
    "aware", "unaware", "sure", "unsure", "convinced", "afraid", "glad", "confident", "eager", "unable", "likely", "unlikely",
    "issued", "given", "granted", "awarded", "offered", "assigned", "allotted", "allocated", "sent", "shown", "told", "taught",
    "promised", "denied", "handed", "lent", "afforded"};
const std::unordered_set<std::string> kAbstractMassWords = {"life", "love", "death", "nature", "knowledge", "peace", "freedom", "liberty",
                                                  "beauty", "truth", "wisdom", "happiness", "joy", "hope", "justice", "faith",
                                                  "grace", "glory", "misery", "sorrow", "suffering", "chaos", "harmony", "magic"};
const std::unordered_set<std::string> kGradingWords = {"great", "greater", "greatest", "best", "finest", "good", "better", "bad",
                                                  "worse", "worst", "key", "ultimate", "supreme", "true", "real", "perfect",
                                                  "ideal"};
const std::unordered_set<std::string> kSaysNoKindStanceWords = {
    "essentially", "basically", "fundamentally", "ultimately", "really", "truly", "indeed", "effectively", "virtually",
    "practically", "literally", "metaphorically", "figuratively", "symbolically", "arguably", "almost", "nearly", "quasi",
    "somehow", "supposedly", "seemingly"};
const std::unordered_set<std::string> kSaysNoKindOrdinalWords = {"second", "third", "fourth", "fifth", "sixth", "seventh", "eighth",
                                                        "ninth", "tenth"};
const std::unordered_set<std::string> kSaysNoKindSignWords = {
    "metaphor", "symbol", "emblem", "allegory", "simile", "metonym", "metonymy", "synecdoche", "euphemism", "personification",
    "embodiment", "epitome", "byword", "synonym", "microcosm", "analogy", "testament", "caricature", "parody"};
const std::unordered_set<std::string> kSaysNoKindTowardWords = {"for", "to", "into", "against", "toward", "towards"};
// What a list's kind may not be (see Reader::lists). A slot, not what fills it: said of anything at all.
const std::unordered_set<std::string> kListSlotWords = {
    "item", "object", "individual", "entity", "product", "good", "commodity", "service", "facility", "location", "destination",
    "characteristic", "property", "attribute", "quality", "trait", "parameter", "variable", "phenomenon", "circumstance",
    "detail", "value", "task", "action", "position", "class", "category", "subtype", "subclass", "variant", "version", "size",
    "dimension", "mode", "format", "cost", "expense", "charge", "price", "power", "space", "response", "impact", "ability",
    "combination", "arrangement", "tendency", "development", "provision", "criterion", "occasion", "interest", "input",
    "output", "being", "account", "setting", "domain", "body", "force", "line", "operation", "initiative", "model", "title",
    "party", "folk", "population",
    "unit", "ingredient", "risk", "barrier", "constraint", "marker", "creation", "fringe", "figure", "name", "theme",
    "pattern", "structure", "system", "program", "programme", "project", "application", "amenity",
    "attraction", "possession", "offering", "necessity", "essential", "basic", "supply", "provision", "stressor", "trigger",
    "complaint", "abnormality", "complication", "disturbance", "difficulty", "obstacle", "peculiarity", "nicety", "vagary"};
// A standing toward someone or something: of whom, the list does not say.
const std::unordered_set<std::string> kListTowardWords = {
    "rival", "ally", "enemy", "foe", "competitor", "partner", "neighbor", "neighbour", "opponent", "supporter", "critic",
    "friend", "follower", "counterpart", "member", "perpetrator", "victim", "donor", "client", "customer", "stakeholder",
    "contributor", "participant", "beneficiary", "recipient", "representative", "delegate", "colleague", "peer",
    "contemporary", "predecessor", "successor", "ancestor", "descendant", "relative", "associate", "adviser", "advisor",
    "backer", "sponsor", "patron", "proponent", "advocate", "adherent", "believer", "defender", "champion", "signatory",
    "suspect", "provider", "supplier", "user", "owner", "holder", "possessor", "host", "guest", "visitor", "volunteer",
    "expert", "specialist", "professional", "authority", "luminary", "dignitary", "notable", "celebrity", "giant", "master",
    "observer", "icon", "legend", "star", "great", "brother", "sister", "son", "daughter", "wife", "husband", "parent",
    "cousin", "uncle", "aunt", "nephew", "niece", "sibling", "heir"};
// Words that count or sort what comes after "of": "types of fruit", "a number of countries".
const std::unordered_set<std::string> kListCountWords = {
    "type", "kind", "sort", "form", "variety", "class", "category", "number", "range", "lot", "group", "array", "host", "series",
    "set", "selection", "collection", "list", "dozen", "hundred", "thousand", "million", "plenty", "couple", "handful",
    "majority", "example"};
// A name's particles, as written inside a name ("Museo del Sitio", "Ludwig van Beethoven"), and titles that stand before one.
const std::unordered_set<std::string> kTitleWords = {"maj", "gen", "col", "lt", "capt", "sgt", "cpl", "pvt", "adm", "cmdr", "dr", "mr", "mrs", "ms",
                                                     "prof", "rev", "st", "sr", "jr", "hon", "gov", "sen", "rep", "pres", "supt", "msgr", "fr"};
// Said with a doubt.
const std::unordered_set<std::string> kListDoubtWords = {"potential",   "possible",  "alleged",   "suspected", "presumed",
                                                         "so-called",   "would-be",  "supposed",  "purported", "putative",
                                                         "potentially", "possibly",  "allegedly", "supposedly", "probable",
                                                         "likely",      "apparent",  "seeming",   "self-styled"};
// Words that say of what people, creed or part of the world something is, where no ending says so ("Danish", "Chinese",
// "Russian", "Catholic", "Communist" end in what does).
const std::unordered_set<std::string> kListAdjectivalWords = {
    "french",   "dutch",  "czech",   "welsh",   "greek",   "swiss",    "thai",     "german",     "roman",    "afghan", "arab",
    "soviet",   "nazi",   "hindu",   "muslim",  "moslem",  "protestant", "lutheran", "tibetan",  "cuban",    "ottoman", "puritan",
    "romance",  "latin",  "western", "eastern", "northern", "southern", "iraqi",    "israeli",    "pakistani", "saudi",  "bengali",
    "nepali",   "somali", "kuwaiti", "yemeni",  "norse",   "anglo-saxon", "allied", "federal",    "royal",    "imperial"};
class Reader {
 public:
  explicit Reader(std::vector<Fact>& out) : out_(out) {}
  void sentence(const std::string& text, const Sent& s) {
    cur_ = Arg();
    const std::string st = text.substr(s.a, s.b - s.a);
    if (st.size() < 8 || st.size() > 600 || st.back() == '?') { prev_ = Arg(); return; }
    std::vector<Tok> ts = tokenize(st);
    if (ts.size() < 3 || ts.size() > 80) { prev_ = Arg(); return; }
    sa_ = s;
    // a sentence's clauses joined by ";" (outside brackets) are read one by one, each a clause of its own: "it" in one is the
    // subject of the one before, as between two sentences. After a sentence whose clauses have different subjects, the next
    // sentence's "it" may be any of them: none
    const int n = (int)ts.size();
    int depth = 0, parts = 0;
    bool same = true, quoted = false;
    Arg first;
    for (int a = 0, e = 0; e <= n; e++) {
      if (e < n) {
        if (ts[e].w == "(" || ts[e].w == "[") depth++;
        else if (ts[e].w == ")" || ts[e].w == "]") depth = depth > 0 ? depth - 1 : 0;
        // words the text quotes are somebody's, and may be quoted to be refuted ("All dogs are mammals; therefore, all mammals
        // are dogs."): not split
        else if (ts[e].w == "\xE2\x80\x9C") quoted = true;
        else if (ts[e].w == "\xE2\x80\x9D") quoted = false;
        else if (ts[e].w == "\"") quoted = !quoted;
        if (ts[e].w != ";" || depth || quoted) continue;
      }
      if (parts) { prev_ = cur_; cur_ = Arg(); }
      tail_part_ = parts > 0;
      part(ts, a, e);
      if (!parts) first = cur_;
      else same = same && cur_.kind == first.kind && cur_.name == first.name;
      parts++;
      a = e + 1;
    }
    prev_ = same ? cur_ : Arg();
  }

 private:
  std::vector<Fact>& out_;
  Arg prev_, cur_;
  Sent sa_{};
  bool freq_ = false;  // the sentence says how often ("sometimes", "usually"): hedged
  bool tail_part_ = false;  // reading a part after a sentence's first ";"

  static Arg name_arg(const NP& np) {
    Arg a;
    if (np.a < 0 || np.name.empty()) return a;
    a.kind = A_NAME; a.name = np.name; a.ntype = np.ntype;
    a.kind_name = np.ntype == N_CONCEPT;
    a.particular = np.ntype == N_CONCEPT && (np.det == "the" || np.poss);
    a.ambiguous = np.ambiguous;
    a.as_written = np.as_written;
    // "each" goes through the things at hand one by one ("Each vehicle was a medallion", "Each cell is a life factory"): what
    // it says is of them, not of the kind
    a.narrowed = np.ntype == N_CONCEPT && (np.qual || np.lead_qual || np.det == "most" || np.det == "many" || np.det == "some" || np.det == "certain" ||
                                           np.det == "various" || np.det == "numerous" || np.det == "few" || np.det == "several" || np.det == "each");
    // a possessive ("the world's"): the name is of the owner, not of what the phrase names
    const char last = np.name.back();
    if (last == '\'' || (np.name.size() >= 3 && np.name.compare(np.name.size() - 3, 3, "\xE2\x80\x99") == 0)) return Arg();
    return a;
  }
  void emit(const Arg& s0, uint16_t rel, const Arg& o, bool neg, bool hedged, int32_t when, uint32_t count = 0) {
    if (s0.kind != A_NAME || rel == R_NONE || o.kind == A_NONE) return;
    if (o.kind == A_NAME && lower(o.name) == lower(s0.name)) return;
    // one particular thing the text does not name ("the city was a trading centre"): nothing is said of the kind
    if (s0.particular || (o.kind == A_NAME && o.particular)) return;
    // some things of a kind ("great leaders are conduits", "most cancers are carcinomas"): nothing is said of the kind (what
    // is said of a kind's things holds of the things of any kind within it, so an object may drop its qualifiers: "Mumbai is
    // the largest city" is_a city)
    if (s0.kind_name && s0.narrowed) return;
    Arg s = s0;
    // a sentence's first word that the text writes nowhere else ("Hardy", "Mumbai", "Science"): a name or a kind's word. In a
    // relation that holds of individuals, with another individual ("Montmartre is located in Paris"), it is a name. Said to
    // be a kind of thing ("Hardy was a child prodigy", "Science is a model"), it is read as one thing of that kind: what the
    // kind is it is too, and nothing is read as lying within it
    if (s.ambiguous && !s.as_written.empty() && (rel == R_IS_A || (needs_proper(rel) && o.kind == A_NAME && o.ntype == N_PROPER))) {
      s.kind_name = false; s.ntype = N_PROPER; s.name = s.as_written;
    }
    Arg ob = o;
    // the same at the other end ("Apple was founded by Steve Jobs": the sentence's first word is the fact's object)
    if (ob.kind == A_NAME && ob.ambiguous && !ob.as_written.empty() && needs_proper(rel) && s.ntype == N_PROPER && !s0.ambiguous) {
      ob.kind_name = false; ob.ntype = N_PROPER; ob.name = ob.as_written;
    }
    // relations of individuals; "is among" (member_of) is also read of kinds ("symptoms include fever")
    if (needs_proper(rel) && !(rel == R_MEMBER_OF && s.kind_name && ob.kind == A_NAME && ob.kind_name) && s.ntype != N_PROPER &&
        !(ob.kind == A_NAME && ob.ntype == N_PROPER)) return;
    // ("attended weddings" is no study: a school has a name)
    if ((rel == R_LOCATED_IN || rel == R_CAPITAL_OF || rel == R_FLOWS_INTO || rel == R_BORDERS || rel == R_SAME_AS || rel == R_SEAT_OF ||
         rel == R_STUDIED_AT) &&
        !(ob.kind == A_NAME && ob.ntype == N_PROPER)) return;
    Fact f;
    f.s = s; f.rel = rel; f.o = ob; f.neg = neg; f.hedged = hedged || freq_; f.year = when; f.count = count;
    f.off = sa_.a; f.len = sa_.b - sa_.a; f.line = sa_.line;
    out_.push_back(std::move(f));
  }
  // An object that names something: not a pronoun, not a weak or vague head, not a bare adjective or participle, and not the
  // first half of "X of Y" (the thing named is "X of Y", which no name here says), unless X is a proper name.
  static bool good_object(const std::vector<Tok>& ts, const NP& o, int end) {
    if (o.a < 0 || o.pron || o.vague || o.name.empty()) return false;
    if (o.ntype == N_CONCEPT && o.det.empty() && o.adjlike) return false;
    if (o.ntype == N_CONCEPT && !o.det.empty() && deictic(o.det)) return false;
    if (o.ntype == N_CONCEPT && o.b < end && ts[o.b].lo == "of") return false;
    // "to" before a bare singular word is an infinitive ("used to illuminate")
    if (o.ntype == N_CONCEPT && o.det.empty() && !o.plural && o.a > 0 && ts[o.a - 1].t == T_TO) return false;
    return true;
  }
  // The objects after a verb or preposition at i: a noun phrase, or several joined by commas and "and"/"or".
  std::vector<NP> objects(const std::vector<Tok>& ts, int i, int end, int* stop = nullptr) {
    std::vector<NP> v;
    int k = i;
    for (int n = 0; n < 8 && k < end; n++) {
      NP np = noun_phrase(ts, k, end);
      if (np.a < 0 || np.b <= k) break;
      v.push_back(np);
      k = np.b;
      // ", and" after one phrase, before a phrase with a verb of its own: a new clause ("part of the game, and prices
      // constantly rise"); a list of three or more has its commas before ("A, B, and C will ...")
      const bool comma_and = k + 2 < end && ts[k].w == "," && (ts[k + 1].lo == "and" || ts[k + 1].lo == "or");
      const int j = k + 1 < end && (ts[k].lo == "and" || ts[k].lo == "or") ? k + 1 : comma_and ? k + 2 : -1;
      if (j >= 0) {
        const NP nx = noun_phrase(ts, j, end);
        // "a Combined Heat and Power (CHP) analysis tool", "the Food and Drug Administration's rules": two names joined
        // into the words before a noun they say which of; neither is an object
        if (!comma_and && np.ntype == N_PROPER && nx.a >= 0 && nx.ntype == N_PROPER && nx.b < end &&
            (ts[nx.b].w == "(" || (ts[nx.b].t == T_WORD && !ts[nx.b].cap && letters_word(ts[nx.b].w)))) {
          v.pop_back();
          break;
        }
        if (comma_and && v.size() == 1 && nx.a >= 0 && nx.b < end) {
          int x = nx.b;
          while (x < end && ts[x].t == T_ADV) x++;
          if (x < end && !ts[x].cap && (ts[x].t == T_BE || ts[x].t == T_MODAL || ts[x].t == T_HAVE || ts[x].t == T_DO ||
                                        (ts[x].t == T_VERB && x > nx.b) || (ts[x].t == T_VERB && nx.plural && !ends(ts[x].lo, "ing") && !ends(ts[x].lo, "ed"))))
            break;
        }
        k = j;
        continue;
      }
      if (k + 1 < end && ts[k].w == "," && (ts[k + 1].t == T_WORD || ts[k + 1].t == T_DET)) {
        // a list goes on only while its next item is followed by another comma or by and/or
        NP nx = noun_phrase(ts, k + 1, end);
        if (nx.a >= 0 && nx.b < end && (ts[nx.b].w == "," || ts[nx.b].lo == "and" || ts[nx.b].lo == "or")) { k++; continue; }
      }
      break;
    }
    // "the Ganges Delta, Brahmaputra and Meghna rivers": the last item's noun is the earlier ones' too, so a lone name before
    // it is only the first word of one
    if (v.size() >= 2) {
      const NP& last = v.back();
      if (last.ntype == N_CONCEPT && last.plural && last.first > 0 && ts[last.first].cap)
        v.erase(std::remove_if(v.begin(), v.end() - 1, [](const NP& m) { return m.ntype == N_PROPER && m.name.find(' ') == std::string::npos; }), v.end() - 1);
    }
    if (stop) *stop = k;
    return v;
  }
  Arg subject(const NP& np) {
    if (np.pron) {
      // he/she: the previous sentence's subject, when it was a proper name; it/they: the same, when it was a proper name
      if ((np.name == "he" || np.name == "she" || np.name == "it" || np.name == "they") && prev_.kind == A_NAME && prev_.ntype == N_PROPER) return prev_;
      return Arg();
    }
    if (!np.det.empty() && deictic(np.det)) return Arg();
    if (np.vague) return Arg();
    return name_arg(np);
  }
  // Whether a copula's complement names a kind of the subject: "a/an N", "one of the Ns", "the [largest] N" with a qualifier,
  // or bare plurals ("Mammals are animals").
  static bool kind_complement(const NP& o, const NP& snp, bool one_of) {
    if (o.ntype != N_CONCEPT || o.vague) return false;
    if (one_of) return o.plural;
    if (o.det == "a" || o.det == "an") return true;
    if (o.det == "the") return o.qual;
    if (o.det.empty()) return o.plural && (snp.plural || snp.ntype == N_PROPER) && !o.adjlike;
    return false;
  }
  // One clause of a sentence, tokens [a, e).
  void part(const std::vector<Tok>& ts, int a, int e) {
    if (e - a < 3) return;
    // what kind a list's items are is said whatever the clause says, and however often
    freq_ = false;
    lists(ts, a, e);
    // "sometimes", "often", "usually": not always, so what the clause states may be so (hedged), not is
    for (int x = a; x < e; x++) {
      const std::string& w = ts[x].lo;
      if (w == "sometimes" || w == "often" || w == "usually" || w == "occasionally" || w == "rarely" || w == "seldom" || w == "frequently" ||
          w == "typically" || w == "generally" || w == "mostly" || w == "partly" || w == "partially")
        freq_ = true;
    }
    roles(ts, a, e);
    // a leading "If/Unless ..." clause is a condition: no fact
    const std::string& w0 = ts[a].lo;
    if (w0 == "if" || w0 == "unless" || w0 == "suppose" || w0 == "imagine" || w0 == "when" || w0 == "although" || w0 == "while" ||
        w0 == "because" || w0 == "whether")
      return;
    // a connective set off by a comma ("However, ...", "In addition, ...", "For example, ...") joins the clause to what came
    // before and is no part of it
    int i = after_connective(ts, a, e);
    // a leading date ("In 1969, ...", "On July 20, 1969, ...") is the clause's date
    int32_t when = 0;
    if (e - i > 3 && (ts[i].lo == "in" || ts[i].lo == "on" || ts[i].lo == "by" || ts[i].lo == "during")) {
      Arg d;
      const int n = date_at(ts, i + 1, e, d);
      if (n) { when = d.year; i += 1 + n; if (i < e && ts[i].w == ",") i++; }
    }
    clause(ts, i, e, when);
  }
  // A role written before a person's name ("astronauts Rick Mastracchio and Mike Hopkins", "Judges Brett Kavanaugh and
  // Janice Rogers Brown", "English telegraph worker Joseph May"): the person is one, whatever the clause says. A role in the
  // plural before names joined by "and" is each one's.
  void roles(const std::vector<Tok>& ts, int a, int e) {
    for (int x = a; x + 1 < e; x++) {
      if (ts[x].t != T_WORD || !letters_word(ts[x].w) || !ts[x + 1].cap || !kPersonRoleWords.count(singular(ts[x].lo))) continue;
      if (x - 1 >= a && possessive(ts[x - 1].w)) continue;  // "Germany's chancellor Merkel" says whose, which the role is too
      NP np = noun_phrase(ts, ts[x].cap ? x : std::max(a, x - 1), e);
      if (np.a < 0 || np.ntype != N_PROPER || np.role.empty() || np.b <= x + 1) np = noun_phrase(ts, x, e);
      if (np.a < 0 || np.ntype != N_PROPER || np.role.empty()) continue;
      Arg role;
      role.kind = A_NAME; role.ntype = N_CONCEPT; role.kind_name = true; role.name = np.role;
      Arg who = name_arg(np);
      who.ambiguous = false;
      emit(who, R_IS_A, role, false, false, 0);
      int k = np.b;
      if (singular(ts[x].lo) != ts[x].lo)
        while (k + 1 < e && (ts[k].lo == "and" || ts[k].w == ",")) {
          const int j = ts[k].w == "," && k + 2 < e && ts[k + 1].lo == "and" ? k + 2 : k + 1;
          NP more = noun_phrase(ts, j, e);
          if (more.a != j || more.ntype != N_PROPER || !more.det.empty()) break;
          emit(name_arg(more), R_IS_A, role, false, false, 0);
          k = more.b;
        }
      x = k - 1;
    }
  }
  // Where the clause starts after a connective and its comma: a closed list of words that only join ("however", "moreover",
  // "thus", "in addition", "for example"). None of them hedges, denies or supposes ("otherwise", "perhaps", "instead" do).
  static int after_connective(const std::vector<Tok>& ts, int a, int e) {
    static const char* const one[] = {"however", "moreover", "furthermore", "thus", "therefore", "hence", "indeed", "also", "additionally",
                                      "nevertheless", "nonetheless", "meanwhile", "finally", "today", "nowadays", "currently", "overall",
                                      "besides", "consequently", "similarly", "likewise", "generally", "typically", "usually"};
    static const char* const two[][2] = {{"in", "addition"}, {"in", "fact"}, {"for", "example"}, {"for", "instance"}, {"in", "general"},
                                         {"in", "particular"}, {"in", "contrast"}, {"of", "course"}};
    if (a + 2 < e && ts[a + 1].w == ",")
      for (const char* w : one) if (ts[a].lo == w) return a + 2;
    if (a + 3 < e && ts[a + 2].w == ",")
      for (auto& w : two) if (ts[a].lo == w[0] && ts[a + 1].lo == w[1]) return a + 3;
    if (a + 4 < e && ts[a + 3].w == "," && ts[a].lo == "as" && ts[a + 1].lo == "a" && ts[a + 2].lo == "result") return a + 4;
    return a;
  }
  // ---- Lists: "Ys such as A, B and C", "Ys, including A and B", "A, B and other Ys": each item is among the Ys (member_of,
  // as "Ys include A" is read; see list_fact for why not is_a), whatever the clause around the list says. A list names its
  // kind literally (no figure is drawn this way), so none of the copula's doubts about figures apply; what applies is where
  // a phrase starts and ends, and what it hangs on.
  // The reader has no dictionary to tell an unknown verb from a noun, so a phrase read backwards, or forwards into a clause
  // that goes on, may have taken the clause's verb into the name ("birds eat insects such as beetles", "fruits such as apples
  // provide ..."). It reads only what cannot be that:
  // - the kind before "such as" or "including": the plural noun right before it, alone, or with the one word before it when
  //   that word is a known adjective, or stands right after a preposition or an article ("of fossil fuels such as coal").
  //   Fewer words name a wider kind, which holds whatever the narrower one holds
  // - the kind after "and other": the words up to the first plural noun, which must end the phrase ("other fossil fuels";
  //   in "other fruits provide vitamins" the phrase went on into the clause)
  // - an item: a proper name; or one common noun; or two or three words between firm bounds, none of them a plural or a
  //   verb's form before the last ("apples provide ...", "eating fruit"): see list_item and item_before. A kind's item with
  //   a clause after it ("proteins related to ...", "plants that ...") is some of that kind: nothing
  // - no kind that names a slot and not what fills it ("things", "items", "characteristics", "products": names_no_kind), a
  //   part or a tie ("components", "symptoms": the relational nouns), a standing toward someone ("rivals", "partners",
  //   "supporters": stands_toward); of a kind's items no role people play ("teachers and other leaders"); none said with a
  //   doubt ("potential perpetrators", "so-called experts")
  // - what the kind's phrase hangs on: "Xs of Ys such as A" does not say which of the two A is, unless X only counts or
  //   sorts Ys ("types of fruit", "a number of countries"); after a comma the same of any preposition ("services to other
  //   operators, including line maintenance", "artists, with socialist leanings, such as ..."); "nutrients and trace
  //   metals, including zinc and folate", "vitamins and minerals": two kinds, and the list does not say whose each item is
  // - "Danish, Dutch and other European competitors", "Communist, Fascist and other organizations": a word that says of
  //   what people or creed something is describes the noun after the list and is no item (adjectival), except among
  //   languages, which are named so
  static bool lower_plural(const Tok& t) { return t.t == T_WORD && !t.cap && singular(t.lo) != t.lo; }
  static bool ends(const std::string& w, const char* x) { const size_t n = strlen(x); return w.size() > n + 1 && w.compare(w.size() - n, n, x) == 0; }
  static bool article(const std::string& w) {
    return w == "a" || w == "an" || w == "the" || w == "its" || w == "their" || w == "his" || w == "her" || w == "our" || w == "your" ||
           w == "my" || w == "no" || w == "every";
  }
  static bool counts_or_sorts(const Tok& t) {
    if (t.t == T_NUM || t.t == T_DET) return true;
    return kListCountWords.count(singular(t.lo)) > 0;
  }
  static bool doubts(const std::string& w) { return kListDoubtWords.count(w) > 0; }
  static bool names_no_kind(const std::string& head) {
    return head.size() < 3 || kLex.vague.count(head) || weak_heads().count(head) || role_head(head) || kSaysNoKindSignWords.count(head) ||
           adjectives().count(head) || adj_like(head) || kListSlotWords.count(head) || kLex.nounrel.count(head) || kListTowardWords.count(head);
  }
  static bool adjectival(const std::string& word) {
    std::string w = lower(word);
    if (w.size() > 4 && w.back() == 's' && w[w.size() - 2] != 's') w.pop_back();  // "Americans"
    return ends(w, "ish") || ends(w, "ese") || ends(w, "ian") || ends(w, "ean") || ends(w, "can") || ends(w, "ic") || ends(w, "ist") ||
           kListAdjectivalWords.count(w) > 0;
  }
  // The kind named right before a list's "such as" or "including" (loose): the phrase ends at gb; comma: a comma stood between.
  static bool kind_before(const std::vector<Tok>& ts, int a, int gb, bool comma, bool loose, Arg& kind, std::string& head, int* hang = nullptr) {
    if (gb - 1 < a) return false;
    const Tok& h = ts[gb - 1];
    if (h.t != T_WORD || !letters_word(h.w) || (h.cap && gb - 1 != 0)) return false;
    for (unsigned char c : h.lo) if (!(isalpha(c) || c == '-' || c >= 0x80)) return false;  // "the 1950s"
    // a sentence's first word that the text writes only with a capital names a people ("Wampanoags, including ...")
    if (h.cap && t_caps && t_caps->upper.count(h.lo) && !t_caps->lower.count(h.lo)) return false;
    head = singular(h.lo);
    if (head == h.lo) {
      // "all stages of child development, including infancy": the things are named in the plural before "of", and what follows
      // says which ones
      int x = gb - 2, n = 0;
      while (x >= a && n < 2 && ts[x].t == T_WORD && !ts[x].cap && singular(ts[x].lo) == ts[x].lo) { x--; n++; }
      if (x >= a && (ts[x].lo == "the" || ts[x].lo == "a" || ts[x].lo == "an")) x--;
      if (n < 2 && x - 1 >= a && ts[x].lo == "of" && ts[x - 1].t == T_WORD && !ts[x - 1].cap && singular(ts[x - 1].lo) != ts[x - 1].lo &&
          !counts_or_sorts(ts[x - 1]))
        return kind_before(ts, a, x, false, loose, kind, head, hang);
      return false;
    }
    if (names_no_kind(head)) return false;  // a plural names the kind's things
    std::string mod;
    if (gb - 2 >= a) {
      const Tok& m = ts[gb - 2];
      if (m.t == T_WORD && letters_word(m.w) && !(m.cap && gb - 2 != 0) && !kLex.qual.count(m.lo) && singular(m.lo) == m.lo && !doubts(m.lo)) {
        bool safe = adjectives().count(m.lo) > 0;
        if (!safe && gb - 3 >= a) {
          const Tok& l = ts[gb - 3];
          safe = (l.t == T_PREP || article(l.lo)) && !(ends(m.lo, "ing") && !participle_adjective(m.lo));
        }
        if (safe) mod = m.lo;
      }
    }
    // back over the rest of the phrase (its other words, its determiners, a noun joined to it) to what it hangs on
    int p = gb - 2;
    for (int n = 0; n < 8 && p >= a; n++, p--) {
      const Tok& t = ts[p];
      if (t.lo == "and" || t.lo == "or" || doubts(t.lo)) return false;
      const bool participle = t.t == T_VERB && (ends(t.lo, "ed") || ends(t.lo, "ing"));
      if (!(t.t == T_WORD || t.t == T_DET || t.t == T_ADV || t.t == T_NUM || participle)) break;
    }
    // "countries in these waters such as the United States": a phrase that points back names things the text spoke of, and
    // the list may be of something else before it
    for (int x = std::max(gb - 3, a); x < gb - 1; x++)
      if (ts[x].lo == "these" || ts[x].lo == "those" || ts[x].lo == "this" || ts[x].lo == "that") return false;
    // "45 states that operate lotteries, including Puerto Rico": after a comma the list may hang on what the clause is about
    if (comma)
      for (int x = a; x <= p; x++)
        if (ts[x].lo == "that" || ts[x].lo == "which" || ts[x].lo == "who" || ts[x].lo == "whose" || ts[x].lo == "whom" || ts[x].lo == "where") return false;
    if (p >= a && (ts[p].t == T_PREP || ts[p].t == T_TO)) {
      const bool of = ts[p].lo == "of";
      const bool counted = of && p - 1 >= a && counts_or_sorts(ts[p - 1]);
      if (!counted) {
        if (comma && p > a) return false;
        // "including" hangs more loosely than "such as": "artists in varying styles including ..." lists artists
        if ((of || loose) && p - 1 >= a && (ts[p - 1].t == T_WORD || ts[p - 1].t == T_NUM || ts[p - 1].t == T_DET)) return false;
      }
    }
    kind = Arg();
    kind.kind = A_NAME; kind.ntype = N_CONCEPT; kind.kind_name = true;
    kind.name = mod.empty() ? head : mod + " " + head;
    if (hang) *hang = p;
    return true;
  }
  // Whether a list's item, read forwards from the list's start or its last comma, names what it seems to.
  static bool list_item(const std::vector<Tok>& ts, const NP& m, int e) {
    if (!good_object(ts, m, e) || m.poss) return false;
    if (m.b + 1 < e && ((ts[m.b].lo == "such" && ts[m.b + 1].lo == "as") || ts[m.b].lo == "including")) return false;  // a kind of its own list
    // the list's last "and", then one more: two words joined inside one item ("swamps, and reed and papyrus wetlands")
    if (m.a - 1 >= 0 && m.b < e && (ts[m.a - 1].lo == "and" || ts[m.a - 1].lo == "or") && (ts[m.b].lo == "and" || ts[m.b].lo == "or")) return false;
    // "Alta May Hulett": a capitalized word right after is the name's own, whatever else the word may be
    if (m.ntype == N_PROPER) {
      // "the Museo del Sitio": a name's particle right before means the name began earlier
      if (m.a - 1 >= 0 && kNameParticleWords.count(ts[m.a - 1].w)) return false;
      return !(m.b < e && ts[m.b].cap && ts[m.b].t != T_PUNCT && ts[m.b].t != T_CONJ);
    }
    if (m.first < 0 || ts[m.b - 1].t != T_WORD) return false;
    // "strict price controls, ...": the item's own last word read as a verb, where the list goes on or ends right after it
    if (m.b < e && !ts[m.b].cap && (ts[m.b].t == T_VERB || ts[m.b].t == T_WORD) &&
        (m.b + 1 >= e || ts[m.b + 1].t == T_PUNCT || ts[m.b + 1].lo == "and" || ts[m.b + 1].lo == "or")) return false;
    // "separating patients and categorising them": a verb's form with what it acts on after it
    if (ends(ts[m.b - 1].lo, "ing") && m.b < e && !(ts[m.b].t == T_PUNCT || ts[m.b].lo == "and" || ts[m.b].lo == "or")) return false;
    // some of the kind: a clause after it
    if (m.b < e && (ts[m.b].t == T_WH || ((ts[m.b].t == T_VERB || ts[m.b].t == T_WORD) && !ts[m.b].cap && (ends(ts[m.b].lo, "ed") || ends(ts[m.b].lo, "ing")))))
      return false;
    const int words = m.b - m.first;
    bool adjs = true;
    for (int x = m.first; x < m.b - 1; x++) {
      if (lower_plural(ts[x]) || ts[x].t != T_WORD) return false;
      if (ends(ts[x].lo, "ing") && !participle_adjective(ts[x].lo)) return false;
      adjs = adjs && (adjectives().count(ts[x].lo) || kLex.qual.count(ts[x].lo));
    }
    if (words > 3 || (words == 3 && !adjs)) return false;
    // what a verb taken into the phrase would have after it ("rice provide the ...")
    if (words >= 2 && !adjs && m.b < e && (ts[m.b].t == T_DET || ts[m.b].t == T_PRON || ts[m.b].t == T_NUM || ts[m.b].t == T_NEG)) return false;
    return true;
  }
  // A list's item read backwards from where it ends (b): chained: a comma before it is the list's own.
  static bool item_before(const std::vector<Tok>& ts, int a, int b, bool chained, NP& m) {
    if (b - 1 < a) return false;
    const Tok& h = ts[b - 1];
    if (!letters_word(h.w)) return false;
    int s = b - 1;
    if (h.cap && (h.t == T_WORD || h.t == T_VERB)) {
      // a proper name: the capitalized words before it too, and "of", "de" between two of them
      for (;;) {
        if (s - 1 >= a && ts[s - 1].cap && (ts[s - 1].t == T_WORD || ts[s - 1].t == T_VERB)) { s--; continue; }
        if (s - 2 >= a && ts[s - 2].cap && (ts[s - 1].lo == "of" || ts[s - 1].lo == "de" || ts[s - 1].lo == "for" || ts[s - 1].lo == "von" || ts[s - 1].lo == "van")) { s -= 2; continue; }
        break;
      }
      if (s - 1 >= a && ts[s - 1].t == T_DET) { if (ts[s - 1].lo != "the") return false; s--; }  // "our Allies": theirs, not a name
      // a name's word in lower case right before ("Rhys ap Rhys", "Kbor er Roumia"): the name starts earlier
      if (s - 1 >= a && ts[s - 1].t == T_WORD && !ts[s - 1].cap) return false;
      if (s - 1 >= a && ts[s - 1].lo == "by") return false;  // "Hayes by Andrews, and other portraits": whose work, not the work
      m = noun_phrase(ts, s, b);
      return m.a == s && m.b == b && (m.ntype == N_PROPER || m.ambiguous) && good_object(ts, m, b);
    }
    if (h.t != T_WORD) return false;
    while (s - 1 >= a && ts[s - 1].t == T_WORD && !ts[s - 1].cap && b - s < 4) s--;
    const int words = b - s;
    if (words > 3) return false;
    const Tok* l = s > a ? &ts[s - 1] : nullptr;
    bool adjs = true;
    for (int x = s; x < b - 1; x++) {
      if (lower_plural(ts[x]) || (ends(ts[x].lo, "ing") && !participle_adjective(ts[x].lo))) return false;
      adjs = adjs && (adjectives().count(ts[x].lo) || kLex.qual.count(ts[x].lo));
    }
    // a participle right before may be the item's own word ("dried fruit and other snacks") or the clause's verb
    if (l && l->t == T_VERB && (ends(l->lo, "ed") || ends(l->lo, "ing") || ends(l->lo, "en"))) return false;
    if (l && (l->t == T_TO || l->t == T_MODAL || l->t == T_DO || l->t == T_NEG || (l->t == T_WORD && l->cap))) return false;
    // one word that says how something is ("not very intuitive, and other proofs", "instructional and other competencies")
    if (words == 1 && ((l && l->t == T_ADV) || adjectives().count(h.lo) || adj_like(h.lo) || ends(h.lo, "ional") || ends(h.lo, "ical"))) return false;
    if (words >= 2 && !adjs) {
      const bool firm = l && (l->t == T_PREP || article(l->lo) || l->t == T_BE || l->t == T_HAVE || l->t == T_VERB || (chained && l->w == ","));
      if (!firm) return false;
      if ((l->t == T_BE || l->t == T_HAVE) && (ends(ts[s].lo, "ed") || ends(ts[s].lo, "en"))) return false;
    }
    int from = s;
    if (l && l->t == T_DET) {
      // "some eat fruit", "many use tools": a determiner that stands alone too does not bind the words after it
      if (words >= 2 && !adjs && !article(l->lo)) return false;
      from = s - 1;
    }
    m = noun_phrase(ts, from, b);
    return m.a == from && m.b == b && m.ntype == N_CONCEPT && good_object(ts, m, b) && !m.poss;
  }
  void list_fact(const NP& m, const Arg& kind, const std::string& head) {
    const Arg it = name_arg(m);
    if (it.kind != A_NAME || m.head == head || lower(it.name) == kind.name) return;
    if (it.name.find("--") != std::string::npos || it.name.find('*') != std::string::npos) return;
    {
      // a joined word that says how or where ("Antwerp-centered", "one-of-a-kind", "adult-child"): no name
      const std::string last = lower(it.name.substr(it.name.rfind(' ') + 1));
      const size_t hyphens = (size_t)std::count(last.begin(), last.end(), '-');
      if (hyphens && (m.ntype != N_PROPER || hyphens > 1 || ends(last, "ed") || ends(last, "ing") || ends(last, "based"))) return;
    }
    if (m.ntype == N_PROPER && it.name.find(' ') == std::string::npos) {
      // one capitalized word: a letter ("vitamins C and K."), some of a people ("insurgents, including Arabs"), or a
      // common noun the text writes in lower case elsewhere ("Departments", "Tanks" in a heading): no name
      const std::string lo = lower(it.name);
      size_t letters = 0;
      for (unsigned char c : lo) letters += isalpha(c) || c >= 0x80;
      if (letters < 2 || kTitleWords.count(lo)) return;  // "the remaining troops, including Maj."
      if (lo.size() > 4 && lo.back() == 's' && lo[lo.size() - 2] != 's' && adjectival(lo)) return;
      if (t_caps && (t_caps->lower.count(lo) || t_caps->lower.count(singular(lo)))) return;
    }
    if (it.kind_name && !it.ambiguous && (role_person(head) || abstract_mass(head))) return;
    // A list says its items are among the Ys, as "Ys include X" does: member_of. It speaks of the things at hand ("food and
    // other materials", "organic wastes, including food and paper") and says of a kind among them neither that all of it is a
    // Y nor what else is; and what some text says a Y is ("organizations are an acceptable battlefield") is said of the Ys it
    // speaks of, not of each thing some other list names among them. So a list draws no sphere of Y around its items, and
    // nothing is read through it
    Arg x = it;
    if (x.ambiguous && !x.as_written.empty() && singular(lower(x.as_written)) == lower(x.as_written)) {
      // a sentence's first word, not a plural: a name ("Andrade and other historians")
      x.kind_name = false; x.ntype = N_PROPER; x.name = x.as_written;
    }
    emit(x, R_MEMBER_OF, kind, false, false, 0);
  }
  void lists(const std::vector<Tok>& ts, int a, int e) {
    for (int k = a + 1; k + 1 < e; k++) {
      int from = -1;
      const bool like = ts[k].lo == "like" && ts[k - 1].w != ",";
      if (ts[k].lo == "such" && ts[k + 1].lo == "as") from = k + 2;
      else if (ts[k].lo == "including" || like) from = k + 1;
      if (from >= 0) {
        const bool comma = ts[k - 1].w == ",";
        Arg kind;
        std::string head;
        int hang = a - 1;
        if (!kind_before(ts, a, comma ? k - 1 : k, comma, from == k + 1, kind, head, &hang)) continue;
        int stop = from;
        const std::vector<NP> items = objects(ts, from, e, &stop);
        // "like" is as often a verb ("Students like pizza"): read as "such as" only where it cannot be one, after a word that
        // starts the phrase of an object ("send data to devices like the Fitbit", "uses gaits like trotting"), or when the
        // phrase is the clause's subject and its verb comes after the list ("Fitness devices like the Fitbit send data")
        if (like) {
          const bool object = hang >= a && (ts[hang].t == T_PREP || ts[hang].t == T_TO || article(ts[hang].lo) || ts[hang].t == T_BE ||
                                            ts[hang].t == T_HAVE || (ts[hang].t == T_VERB && hang > a));
          int x = stop;
          while (x < e && ts[x].t == T_ADV) x++;
          const bool subject = hang < a && x < e && (ts[x].t == T_VERB || ts[x].t == T_BE || ts[x].t == T_MODAL || ts[x].t == T_HAVE);
          if (!object && !subject) continue;
        }
        // "speakers, including those using Amharic": the list starts with something else than a name
        if (items.empty() || items[0].a != from) continue;
        // "cancers including colon, breast and ovarian cancers": the list ends in the kind's own noun, and its items say
        // which of the kind, as "ovarian" does: no names
        bool modifiers = false;
        for (const NP& m : items) modifiers = modifiers || (m.ntype == N_CONCEPT && m.head == head);
        if (modifiers) continue;
        for (const NP& m : items)
          if (list_item(ts, m, e)) list_fact(m, kind, head);
        continue;
      }
      // "and other Ys", "and countless other Ys", "and many other Ys"
      const bool many_other = k + 3 < e && ts[k + 2].lo == "other" &&
                              (ts[k + 1].lo == "countless" || ts[k + 1].lo == "many" || ts[k + 1].lo == "several" || ts[k + 1].lo == "numerous" ||
                               ts[k + 1].lo == "various" || ts[k + 1].lo == "innumerable" || ts[k + 1].lo == "myriad");
      if ((ts[k].lo == "and" || ts[k].lo == "or") && (ts[k + 1].lo == "other" || many_other) && k + 2 < e) {
        const NP g = noun_phrase(ts, many_other ? k + 2 : k + 1, e);
        if (g.a < 0 || g.ntype != N_CONCEPT || !g.plural || g.poss || g.first < 0 || g.b - g.first > 3 || names_no_kind(g.head)) continue;
        bool whole = ts[g.b - 1].t == T_WORD;
        for (int x = g.first; x < g.b - 1; x++) whole = whole && ts[x].t == T_WORD && !lower_plural(ts[x]) && !doubts(ts[x].lo);
        for (int x = g.a; x < g.first; x++) whole = whole && !doubts(ts[x].lo);
        // "vitamins and minerals": two kinds
        if (g.b + 1 < e && (ts[g.b].lo == "and" || ts[g.b].lo == "or") && (ts[g.b + 1].t == T_WORD || ts[g.b + 1].t == T_DET)) whole = false;
        if (!whole) continue;
        Arg kind = name_arg(g);
        if (kind.kind != A_NAME) continue;
        kind.particular = false;
        const bool tongues = g.head == "language" || g.head == "dialect" || g.head == "tongue";
        const bool oxford = ts[k - 1].w == ",";
        int b = oxford ? k - 1 : k;
        for (int n = 0; n < 8; n++) {
          NP m;
          if (!item_before(ts, a, b, n > 0, m)) break;
          const bool more = m.a - 1 >= a && ts[m.a - 1].w == ",";
          if (n > 0 && !more) {
            // the item before a lone comma may be a phrase set before the clause ("In winter, apples and other fruits"),
            // or the end of another list ("shootings and ambushes, suicide and other bombings")
            if (m.a - 1 >= a && (ts[m.a - 1].lo == "and" || ts[m.a - 1].lo == "or")) break;
            if (!oxford && n < 2 && m.a - 1 == a && (ts[a].t == T_PREP || ts[a].t == T_CONJ || ts[a].t == T_ADV || ts[a].t == T_WH || ts[a].t == T_TO)) break;
          }
          // "ministers to the Seym, ambassadors and other officials": the item is the ministers, cut at its own phrase
          if (n > 0 && m.a - 2 >= a && (ts[m.a - 1].t == T_PREP || ts[m.a - 1].t == T_TO) && lower_plural(ts[m.a - 2])) break;
          if (!((m.ntype == N_PROPER || m.ambiguous) && !tongues && adjectival(ts[m.b - 1].w))) list_fact(m, kind, g.head);
          if (!more) break;
          b = m.a - 1;
        }
      }
    }
  }
  // A clause [i, end): subject, verb group, the rest.
  void clause(const std::vector<Tok>& ts, int i, int end, int32_t when) {
    NP snp = noun_phrase(ts, i, end);
    if (snp.a < 0) return;
    // a word that looks plural before a verb in the singular names one thing, as written: "Mechanics is a science",
    // "Chlorpyrifos is an insecticide", "Facilities is a tough job" ("mechanics", not "mechanic")
    if (snp.ntype == N_CONCEPT && snp.plural && !snp.pron && snp.b < end) {
      int v = snp.b;
      if (v + 1 < end && ts[v].t == T_ADV) v++;
      const std::string& vw = ts[v].lo;
      if (vw == "is" || vw == "was" || vw == "has" || vw == "does") {
        const std::string w = ts[snp.b - 1].lo;
        const size_t sp = snp.name.rfind(' ');
        snp.name = (sp == std::string::npos ? std::string() : snp.name.substr(0, sp + 1)) + w;
        snp.head = w;
        snp.plural = false;
      }
    }
    int k = snp.b;
    // "The capital of France is Paris": the subject's "of Y"
    NP of_np;
    if (k + 1 < end && ts[k].lo == "of" && !snp.pron) { of_np = noun_phrase(ts, k + 1, end); if (of_np.a >= 0) k = of_np.b; else return; }
    // an appositive: "Marie Curie, a Polish physicist, discovered ..."; any other text between commas is passed over
    NP appos;
    bool relative = false;
    if (k + 1 < end && ts[k].w == ",") {
      int c = k + 1;
      while (c < end && ts[c].w != ",") c++;
      if (c < end && c - k < 14) {
        if (ts[k + 1].lo == "a" || ts[k + 1].lo == "an") {
          appos = noun_phrase(ts, k + 1, c);
          if (appos.b != c) appos = NP();
        }
        // "Drugs, which suppose to affect the brain, are muscle relaxants": a clause set off after a kind's name says which
        // of its things the writer means as often as it adds to them, and the sentence does not say which
        relative = ts[k + 1].t == T_WH;
        k = c + 1;
      } else return;
    }
    // "(1879-1955)" or "(born 1950)" after a person's name: two words or more, the last no head of a period, war or body
    static const char* const kNotPerson[] = {"period", "war", "era", "age", "dynasty", "empire", "revolution", "century", "kingdom", "republic",
                                             "movement", "society", "company", "church", "university", "act", "party", "reign", "years", "games"};
    bool person = snp.ntype == N_PROPER && snp.name.find(' ') != std::string::npos;
    if (person) {
      const std::string last = lower(snp.name.substr(snp.name.rfind(' ') + 1));
      for (const char* w : kNotPerson) person = person && last != w;
    }
    if (k < end && ts[k].w == "(" && person) {
      int c = k + 1;
      while (c < end && ts[c].w != ")") c++;
      if (c < end) {
        Arg d1, d2;
        if (ts[k + 1].lo == "born" || ts[k + 1].lo == "b.") date_at(ts, k + 2, c, d1);
        else {
          const int n1 = date_at(ts, k + 1, c, d1);
          if (!(n1 && k + 1 + n1 < c && (ts[k + 1 + n1].w == "-" || ts[k + 1 + n1].w == "\xE2\x80\x93") && date_at(ts, k + 2 + n1, c, d2) &&
                d2.year > d1.year && d2.year - d1.year < 120)) { d1 = Arg(); d2 = Arg(); }
        }
        // a name and its years with nothing after, in a later one of a sentence's parts: one of a list, and the years may be
        // of an office ("... served for long periods: Gregory (998-1006); Basil (1010-1016)")
        bool bare = tail_part_;
        for (int x = c + 1; x < end; x++) bare = bare && ts[x].t == T_PUNCT;
        if (bare) { d1 = Arg(); d2 = Arg(); }
        Arg s = name_arg(snp);
        // "Roy Lichtenstein's (1923-1997) paintings": the years are the owner's
        for (const char* ps : {"'s", "\xE2\x80\x99s"}) {
          const size_t n = strlen(ps);
          if (s.kind == A_NAME && s.name.size() > n + 1 && s.name.compare(s.name.size() - n, n, ps) == 0) s.name.resize(s.name.size() - n);
        }
        if (d1.kind == A_DATE) emit(s, R_BORN, d1, false, false, 0);
        if (d2.kind == A_DATE) emit(s, R_DIED, d2, false, false, 0);
        k = c + 1;
      }
    }
    Arg s = subject(snp);
    if (s.kind != A_NAME) return;
    if (relative && s.kind_name) s.narrowed = true;
    cur_ = s;
    if (appos.a >= 0 && appos.ntype == N_CONCEPT && !appos.vague && !appos.adjlike && snp.ntype == N_PROPER) emit(s, R_IS_A, name_arg(appos), false, false, 0);
    // coordinated subjects: "Paris and Lyon are cities"
    std::vector<Arg> subs{s};
    bool plural = snp.plural;
    if (k + 1 < end && ts[k].lo == "and" && snp.ntype == N_PROPER && !snp.pron) {
      NP s2 = noun_phrase(ts, k + 1, end);
      if (s2.a >= 0 && s2.ntype == N_PROPER) { subs.push_back(name_arg(s2)); k = s2.b; plural = true; }
      else return;
    }
    VG g = verb_group(ts, k, end, !plural && !(snp.pron && snp.name == "they"));
    if (g.verb < 0) return;
    int r = g.b;
    if (g.main_be || g.main_have) r = g.verb + 1;
    const bool neg = g.neg;
    NP sn = snp;
    sn.plural = plural;
    for (const Arg& subj : subs) {
      if (of_np.a >= 0) {
        // "The capital of France is Paris": capital_of(Paris, France)
        auto nr = kLex.nounrel.find(snp.head);
        if (g.main_be && nr != kLex.nounrel.end() && nr->second->rel != R_NONE && !nr->second->rev) {
          NP o = noun_phrase(ts, r, end);
          if (o.a >= 0 && o.ntype == N_PROPER && of_np.ntype == N_PROPER && (o.b == end || ts[o.b].t == T_PUNCT)) emit(name_arg(o), nr->second->rel, name_arg(of_np), neg, g.hedged, when);
          return;
        }
        // "The population of X is N"
        if (g.main_be && of_np.ntype == N_PROPER && (snp.head == "population" || snp.head == "area" || snp.head == "length" || snp.head == "height" ||
                                                     snp.head == "depth" || snp.head == "elevation" || snp.head == "width" || snp.head == "diameter")) {
          int q = r;
          while (q < end && (ts[q].t == T_ADV || ts[q].lo == "about" || ts[q].lo == "around" || ts[q].lo == "over" || ts[q].lo == "approximately")) q++;
          Arg v;
          if (value_at(ts, q, end, v) && (v.unit || snp.head == "population")) {
            v.attr = attr_code(snp.head.c_str());
            if (snp.head == "population" && !v.unit) v.unit = unit_code("person");
            if (v.attr) emit(name_arg(of_np), R_QUANTITY, v, neg, g.hedged, when);
          }
        }
        return;  // "the X of Y verb ...": the subject is a part of Y that no name here says
      }
      if (g.main_be) copula(ts, subj, r, end, neg, g.hedged, when, sn, g.future);
      else if (g.main_have) have(ts, subj, r, end, neg, g.hedged, when);
      else verb(ts, subj, sn, g, end, neg, when);
    }
  }
  // Whether "S is a Y" says what kind of thing S is, or uses Y to say something else of S. Read from the sentence's words:
  // - "will be", "would be", "should be", "must be": what S is to be, or ought to be, not what it is ("A civilization will be
  //   a culture in ...", "Each plant will be a metaphor for ...")
  // - a figure's mark after Y: "a civilization in microcosm", "a blessing in disguise", "in a sense", "so to speak"
  // - Y names a sign or a likeness: "a metaphor for", "a symbol of", "the embodiment", "the epitome": what S stands for
  // - of a kind (one name for all its things; said of an individual, these leave its kind as it is: "Paris is the greatest
  //   city", "The Mississippi is truly a splendid river", "Mumbai is a hub for trade"):
  //   - "a" and an ordinal: "Habit is a second nature": like a Y, after another, not one of Y's kind ("the third largest
  //     island", "the fourth caliph" rank one among the Ys; "She was a second wife": one person, who was one)
  //   - a word of stance before Y: "Cities are essentially voids", "Contracts are ultimately relationships", "Society is
  //     indeed a contract": the writer's way of seeing S ("really valuable plants": the word grades the adjective after it)
  //   - a word that grades Y: "War is the great school", "Nature is the great teacher", "Discipline is the most important
  //     good habit", "Exercise is a key component": S's worth, not its kind ("one of the best probiotic foods" ranks it
  //     among them)
  //   - what Y stands toward: "Property is a security for payment", "Satire is a weapon against mediocrity", "a charm to the
  //     Wordsworths", "a window into": a role S plays to something else, which names no kind ("a system for classifying",
  //     "a herb to have on hand", "a technique to relieve pain": a purpose; "an agreement between states": a relation's own
  //     parties). Some literal kinds are said this way too ("a ligand for ankyrin", "a sensitivity to a substance"), and
  //     the sentence does not say which: no kind.
  // - Y says what S is to someone or something, or what it is worth, never what it is: "Malaria is a threat", "Culture is a
  //   threat", "Food is one of the greatest pleasures", "Flour is an ingredient", "Fever is an indicator", "culture is a
  //   mediator", "The ox was an introduction" (a relation's noun, an evaluation, a role among others; see role_head)
  // - of a kind named in the singular with no determiner ("Art", "Disease", "Protein", "Gold"): the kind is named as a mass,
  //   and a kind named so is a kind only of a genus whose kinds are named so too (see mass_genus): "Protein is a
  //   macromolecule", "Gold is a metal", "Malaria is a disease", "Reggae is a music", "Utilitarianism is a doctrine"; "Art is
  //   a school", "Disease is a trial", "Society is an organism", "Culture is a skin", "Structure is an organization", "Risk is
  //   a probability": one such thing likened to it, a figure
  // - of a kind named as countable things ("A play", "Dogs", "The heart"): a genus named by a mass noun of the mind's or
  //   life's states ("a life", "a joy", "a love") is one such thing likened to them: "A play ... is a life lived in an
  //   evening" (see abstract_mass)
  // - Y is no noun phrase but a verb's: a word that takes an object inside it ("were summarized using frequency
  //   distributions", "were stained using standard techniques"), a participle that takes two ("Companies are issued
  //   quotas"), or an adjective that takes a clause ("Teachers were aware teenagers change their minds")
  // - "in itself", "in themselves" after Y: "Each component is a complex system in itself", "a house is a whole wood in
  //   itself": S seen as if it were one, apart from the rest
  // - of a kind, what the sentence says of some of its things, or of them under a condition, not of the kind:
  //   - its things in the past: "Participants were teachers recruited from ...", "Farmers were important rail customers
  //     until the 1960s", "Earlier devices ... were passive cones": the things of the kind the text speaks of, at a time
  //     ("Dinosaurs were reptiles" too: the sentence does not say whether it speaks of the kind or of some of its things).
  //     In the singular the past may define the kind as it was ("A tithe was a political tax", "Cinnamon was one of the
  //     first spices to be traded"), and is read as the kind
  //   - under a condition: "A chemical is an eye irritant if so determined under ...", "is a skin irritant if, when tested
  //     ...": what makes some chemicals irritants, not what chemicals are ("Anger is a healthy emotion when properly
  //     channeled": "when" grades the kind's word, the kind stays)
  //   - the plural said to be one thing: "Jobs are a red herring", "Games are a welcome break", "Models are a powerful
  //     lens": the things together, or the talk of them, likened to one Y. A genus named as a mass may be said so of a
  //     plural ("Nectarines are a low-calorie fruit", "Magpies are a protected native species": see mass_genus), and "a
  //     type of", "a class of" are read before ("Polyphenols are a type of phytochemical")
  //   - "the new Y": "Experts are the new high priests": a likeness to what Y was
  //   - a role a kind of thing plays toward others, or a judgment of it (role_person): "Teachers are leaders", "Teachers
  //     are reformers", "Soldiers are occasional customers", "Poets are fools", "Crops are voracious consumers": what the
  //     things are to someone, and of some of them; of one thing it is that thing's ("Mandela was a leader")
  //   - a stage or sex alone (stage_word): "Adults are tiny insects", "Females are batch spawners": the stage of the kind
  //     the text speaks of
  // These are classes of words, read from the words alone: the reader counts nothing.
  static bool role_head(const std::string& h) {
    const std::unordered_set<std::string>& s = kRoleHeadWords;
    return s.count(h) > 0;
  }
  // Genera whose kinds English names as masses, in the singular with no determiner: matter, food, drugs and their actions,
  // living things named as a mass, conditions, states of mind, processes, activities and fields of knowledge, systems of
  // thought and rule. A compound written as one word ends with its genus ("glycoprotein", "retrovirus", "chemotherapy").
  static bool mass_genus(const std::string& h) {
    const std::unordered_set<std::string>& s = kMassGenusWords;
    if (s.count(h)) return true;
    // one word that ends with its genus: "glycoprotein", "retrovirus", "chemotherapy", "superfood" (the genera that join so)
    static const char* const joins[] = {"protein", "saccharide", "polymer", "peptide", "lipid", "hormone", "nutrient", "vitamin",
                                        "mineral", "metal", "chemical", "material", "fuel", "toxin", "steroid", "conductor",
                                        "transmitter", "virus", "bacterium", "fungus", "plant", "weed", "wood", "fish", "food",
                                        "therapy", "nucleotide", "kinase", "nuclease", "protease", "lipase", "polymerase", "synthase",
                                        "oxidase", "reductase", "phosphatase", "isomerase", "hydrolase", "peptidase", "amylase",
                                        "oxide", "compound", "bird", "worm", "insect"};
    for (const char* j : joins) {
      const size_t n = strlen(j);
      if (h.size() >= n + 2 && h.compare(h.size() - n, n, j) == 0) return true;
    }
    // conditions named by their ending: "arthritis", "fibrosis", "neuropathy", "anemia", "neuralgia"
    for (const char* e : {"itis", "osis", "pathy", "emia", "aemia", "algia"}) {
      const size_t n = strlen(e);
      if (h.size() > n + 2 && h.compare(h.size() - n, n, e) == 0) return true;
    }
    return false;
  }
  // "a martial art", "a visual art": a class of the arts, named so ("Security is an art": a likeness)
  static bool art_class(const std::vector<Tok>& ts, const NP& o) {
    const std::unordered_set<std::string>& s = kArtClassWords;
    return singular(o.head) == "art" && o.b - 2 >= o.first && s.count(ts[o.b - 2].lo) > 0;
  }
  // Genera of things that have names of their own: places, peoples' tongues, bodies of people, works, persons.
  static bool name_genus(const std::string& h) {
    const std::unordered_set<std::string>& s = kNameGenusWords;
    if (s.count(h)) return true;
    // a person named by what they do: "politician", "historian", "musician", "novelist", "chemist"
    return (h.size() > 5 && h.compare(h.size() - 3, 3, "ian") == 0) || (h.size() > 5 && h.compare(h.size() - 3, 3, "ist") == 0);
  }
  // Whether a kind's name, as the sentence writes it, may be a name: capitals inside a word ("LacI", "CRP", "SBOBET"), or a
  // sentence's first word that the text also writes capitalized inside sentences, said to be a thing that has a name of its
  // own ("London is a city", "Haiti is a country", "English is a language"; "Life is a star": the text writes "Life" in its
  // titles, and a star is no genus of named things that life could be one of).
  static bool may_be_name(const std::vector<Tok>& ts, const NP& snp, const std::string& genus) {
    for (int x = std::max(snp.first, snp.a); x < snp.b; x++) {
      const std::string& w = ts[x].w;
      for (size_t c = 1; c < w.size(); c++) if (isupper((unsigned char)w[c])) return true;
      // a word a genus names masses by is the kind's word, written capitalized in a title: "Religion is a teacher"
      if (ts[x].cap && t_caps && t_caps->upper.count(ts[x].lo) && name_genus(genus) && !mass_genus(ts[x].lo) && !mass_genus(singular(ts[x].lo)))
        return true;
    }
    return false;
  }
  // What things of a kind are toward someone or something, or a judgment of them, never their kind: roles in others'
  // affairs ("leader", "customer", "partner", "victim"), and words that praise or blame ("fool", "hero", "villain").
  static bool role_person(const std::string& h) {
    const std::unordered_set<std::string>& s = kRolePersonWords;
    return s.count(h) > 0;
  }
  // A stage or sex of a living thing: alone as a subject it is the stage of the kind the text speaks of ("Adults are tiny
  // insects", "Females are batch spawners", "The larva is an established model system"), not a kind of its own.
  static bool stage_word(const std::string& h) {
    const std::unordered_set<std::string>& s = kStageWordWords;
    return s.count(h) > 0;
  }
  // The first word of a phrase that is a verb's, not a noun's: an adjective that takes a clause ("aware teenagers change
  // their minds"), or a participle that takes two objects ("are issued quotas", "were given land").
  static bool clause_word(const std::string& w) {
    const std::unordered_set<std::string>& s = kClauseWordWords;
    return s.count(w) > 0;
  }
  // A word inside a phrase that takes an object of its own: the phrase is a verb's ("summarized using frequency
  // distributions"), not a kind's name.
  static bool takes_object(const std::string& w) {
    return w == "using" || w == "utilizing" || w == "utilising" || w == "including" || w == "involving" || w == "requiring" ||
           w == "following";
  }
  // Mass nouns of the mind's and life's states, which "a" makes one such thing likened to it ("a life lived in an evening").
  static bool abstract_mass(const std::string& h) {
    const std::unordered_set<std::string>& s = kAbstractMassWords;
    return s.count(h) > 0;
  }
  // Words that grade a kind's name: its worth, not its kind ("the great school", "the best teacher", "a key component").
  static bool grading(const std::string& w) {
    const std::unordered_set<std::string>& s = kGradingWords;
    return s.count(w) > 0;
  }
  // [from, end): the words after the verb; k: the word after Y; one_of: "one of the Ys"; snp: the subject as written.
  static bool says_no_kind(const std::vector<Tok>& ts, const NP& o, const NP& snp, const Arg& s, int from, int k, int end, bool future,
                           bool one_of, bool past = false) {
    const std::unordered_set<std::string>& stance = kSaysNoKindStanceWords;
    const std::unordered_set<std::string>& ordinal = kSaysNoKindOrdinalWords;
    const std::unordered_set<std::string>& sign = kSaysNoKindSignWords;
    const std::unordered_set<std::string>& toward = kSaysNoKindTowardWords;
    if (future) return true;
    if (sign.count(o.head) || sign.count(singular(o.head))) return true;
    auto at = [&](int x, const char* w) { return x < end && ts[x].lo == w; };
    if ((at(k, "in") && (at(k + 1, "microcosm") || at(k + 1, "miniature") || at(k + 1, "disguise") || at(k + 1, "essence") ||
                         at(k + 1, "effect") || at(k + 1, "spirit") || (at(k + 1, "the") && at(k + 2, "making")) ||
                         ((at(k + 1, "a") || at(k + 1, "some")) && (at(k + 2, "sense") || at(k + 2, "way") || at(k + 2, "ways"))))) ||
        (at(k, "at") && at(k + 1, "heart")) || (at(k, "so") && at(k + 1, "to") && at(k + 2, "speak")) || (at(k, "of") && at(k + 1, "sorts")) ||
        (at(k, "in") && (at(k + 1, "itself") || at(k + 1, "themselves") || at(k + 1, "himself") || at(k + 1, "herself"))))
      return true;
    const std::string oh = singular(o.head);
    if (role_head(o.head) || role_head(oh)) return true;
    // a figure: "Safeguarding property is an intricate dance", "Life is a journey", "The region is a melting pot"; and what a
    // thing is a way toward ("A product is a vehicle to deliver value", "Education is the key to success", "a gateway to")
    if (kFigureHeadWords.count(oh) || kFigureHeadWords.count(o.name)) return true;
    if (k < end && (ts[k].lo == "to" || ts[k].lo == "for" || ts[k].lo == "into" || ts[k].lo == "of") && kFigureTowardHeadWords.count(oh)) return true;
    // "Petrarch is a world apart from Dante"
    if (at(k, "apart") || at(k, "unto")) return true;
    // a verb's phrase, not a noun's: "were summarized using ...", "are issued quotas", "were aware teenagers change ..."
    if (o.first >= 0 && clause_word(ts[o.first].lo)) return true;
    for (int x = std::max(o.first, 0); x < o.b; x++) if (takes_object(ts[x].lo)) return true;
    // a sentence's first word the text writes nowhere else is read as one thing of Y's kind (see emit): an individual
    if (!s.kind_name || s.ambiguous) return false;
    if (snp.ntype == N_CONCEPT && !snp.pron) {
      if (snp.det.empty() && !snp.plural) {
        if (!mass_genus(o.head) && !mass_genus(oh) && !art_class(ts, o) && !may_be_name(ts, snp, oh)) return true;
      }
      else if (!o.plural && abstract_mass(o.head)) return true;
    }
    // of some of the kind's things, at a time or under a condition, or of the things as one (see above)
    if (past && snp.plural) return true;
    {
      bool stage = snp.b > snp.a;
      for (int x = std::max(snp.first, snp.a); x < snp.b; x++) stage = stage && stage_word(singular(ts[x].lo));
      if (stage) return true;
    }
    if (at(k, "if") || at(k, "unless") || (k < end && ts[k].w == "," && (at(k + 1, "if") || at(k + 1, "unless")))) return true;
    if (from > 0 && (ts[from - 1].lo == "are" || ts[from - 1].lo == "were") && !o.plural && !one_of && (o.det == "a" || o.det == "an") &&
        !mass_genus(o.head) && !mass_genus(oh))
      return true;
    if (o.det == "the" && o.first >= 0 && ts[o.first].lo == "new" && !ts[o.first].cap) return true;
    if (role_person(oh) || role_person(o.name)) return true;
    if (o.det == "a" || o.det == "an")
      for (int x = o.first; x < o.b; x++) if (ordinal.count(ts[x].lo)) return true;
    for (int x = from; x < o.first; x++)
      if (stance.count(ts[x].lo) && !(x + 1 == o.first && o.words > 1)) return true;
    if (!one_of)
      for (int x = std::max(from, o.a); x < o.b; x++) if (grading(ts[x].lo)) return true;
    if (k + 1 < end && toward.count(ts[k].lo) && ts[k + 1].t != T_WH) {
      const Tok& n = ts[k + 1];
      // "to" before a bare word is as often an infinitive the lexicon has no verb for ("a technique to relieve pain"): a
      // role only before what names someone or something ("to the Wordsworths", "to them", "to Rome")
      const bool infinitive = ts[k].t == T_TO && !(n.t == T_DET || n.t == T_PRON || n.cap);
      const bool purpose = ts[k].lo == "for" && n.lo.size() > 4 && n.lo.compare(n.lo.size() - 3, 3, "ing") == 0;
      if (!infinitive && !purpose) return true;
    }
    return false;
  }
  // NP be ...
  // Whether a denial of the kind o names denies the kind. "is not a single disease", "is not a mere city", "is not the same
  // city": the denial may be of the qualifier alone, and the sentence does not say which, so it denies no kind ("is not a very
  // good sport", "is not a tourist-friendly city": a word read as an adverb before the noun qualifies it too). So may the words
  // after the noun: "is not a party to any treaty", "is not a country for poets", "was not a commodity that came easily", "is
  // not a disease such as albinism", "had not been a struggle between A and B". "was not such a religion" refers back to one
  // said before; "is not used just as a last resort" says it is one and more. "is not a religion." and "is not a fish but a
  // mammal" deny the kind: its name alone, and the clause ends with it. [from, at): the words between the verb and the
  // phrase, the adverbs and denial the reader passed over before it.
  static bool denies_kind(const std::vector<Tok>& ts, const NP& o, int from, int at, int end) {
    if (o.qual || o.words > 1 || o.det == "the") return false;
    for (int x = from; x < o.first; x++)
      if ((x >= at && ts[x].t == T_ADV) || ts[x].lo == "such" || limiter(ts[x].lo)) return false;
    return o.b >= end || ts[o.b].t == T_PUNCT || ts[o.b].t == T_CONJ;
  }
  void copula(const std::vector<Tok>& ts, const Arg& s, int r, int end, bool neg, bool hedged, int32_t when, const NP& snp, bool future) {
    int q = r;
    while (q < end && (ts[q].t == T_ADV || ts[q].t == T_NEG)) { if (ts[q].t == T_NEG && !(q + 1 < end && limiter(ts[q + 1].lo))) neg = true; q++; }
    if (q >= end) return;
    // "is N km long", "is 300 years old"
    {
      Arg v;
      int p = q;
      while (p < end && (ts[p].lo == "about" || ts[p].lo == "around" || ts[p].lo == "over" || ts[p].lo == "approximately" || ts[p].lo == "nearly" || ts[p].lo == "almost")) p++;
      const int n = value_at(ts, p, end, v);
      if (n && v.unit && p + n < end) {
        const std::string& adj = ts[p + n].lo;
        const char* at = adj == "long" ? "length" : adj == "tall" || adj == "high" ? "height" : adj == "wide" ? "width" : adj == "deep" ? "depth" :
                         adj == "old" ? "age" : adj == "heavy" ? "mass" : adj == "across" ? "diameter" : nullptr;
        if (at && s.ntype == N_PROPER) { v.attr = attr_code(at); emit(s, R_QUANTITY, v, neg, hedged, when); }
      }
      if (n) return;
    }
    // "is located in", "was born in", "is made of": a passive verb after be ("are living things": an adjective before a noun)
    if (ts[q].t == T_VERB && !(participle_adjective(ts[q].lo) && q + 1 < end && ts[q + 1].t == T_WORD)) {
      const auto& vs = kLex.verbs.at(ts[q].lo);
      VG g; g.verb = q; g.b = q + 1; g.be = true; g.neg = neg; g.hedged = hedged; g.future = future;
      for (auto& x : vs) if (x.forms & F_PP) { g.spec = x.spec; g.form = F_PP; g.passive = true; break; }
      if (g.passive) verb(ts, s, snp, g, end, neg, when);
      return;
    }
    // "is one of the largest cities"
    bool one_of = false;
    if (q + 2 < end && ts[q].lo == "one" && ts[q + 1].lo == "of") { q += 2; one_of = true; }
    NP o = noun_phrase(ts, q, end);
    if (o.a < 0 || o.pron) return;
    const int k = o.b;
    // "X is a treatment for Y": treats; "X is a risk factor for Y": causes
    if (k + 1 < end && ts[k].lo == "for" && o.ntype == N_CONCEPT && !one_of && (o.det == "a" || o.det == "an" || o.det == "the" || o.det.empty())) {
      const std::string& h = o.head;
      const uint16_t fr = h == "treatment" || h == "cure" || h == "remedy" || h == "therapy" || h == "medication" || h == "drug" ? R_TREATS :
                          (h == "factor" && o.name.find("risk") != std::string::npos) ? R_CAUSES : h == "habitat" || h == "home" ? R_LIVES_IN : R_NONE;
      if (fr != R_NONE) {
        int stop = k + 1;
        for (auto& y : objects(ts, k + 1, end, &stop)) {
          if (!good_object(ts, y, end)) continue;
          if (fr == R_LIVES_IN) emit(name_arg(y), fr, s, neg, hedged, when); else emit(s, fr, name_arg(y), neg, hedged, when);
        }
        return;
      }
    }
    if (one_of && k < end && ts[k].lo == "of") return;
    // "X is the capital of Y", "X is a type of Y", "X is the author of Y"
    if (k + 1 < end && ts[k].lo == "of" && o.ntype == N_CONCEPT && !one_of) {
      auto nr = kLex.nounrel.find(o.head);
      if (nr != kLex.nounrel.end() && nr->second->rel != R_NONE && o.name.find(' ') == std::string::npos) {
        int stop = k + 1;
        std::vector<NP> ys = objects(ts, k + 1, end, &stop);
        // "a type of Y", "a part of Y": the relation the noun names ("a type of" and "is a" state the same is_a)
        for (auto& y : ys) {
          if (!good_object(ts, y, end)) continue;
          // of a kind, a word that grades either noun: "Prophets are the best examples of all human beings", "A public
          // library is an example of true socialism": its worth, not its kind
          if (nr->second->rel == R_IS_A && s.kind_name && !s.ambiguous) {
            bool graded = false;
            for (int x = std::max(o.a, 0); x < o.b; x++) graded = graded || grading(ts[x].lo);
            for (int x = std::max(y.a, 0); x < y.b; x++) graded = graded || grading(ts[x].lo);
            if (graded) continue;
          }
          if (nr->second->rev) emit(name_arg(y), nr->second->rel, s, neg, hedged, when);
          else emit(s, nr->second->rel, name_arg(y), neg, hedged, when);
        }
      }
      return;  // "X is a feature of Y": what X is named only with Y
    }
    if (!kind_complement(o, snp, one_of)) return;
    // "Scientists are hopeful green energy jobs will be included": a verb of its own right after Y; Y is the subject of a
    // clause the first one says something of, and no kind of the subject
    if (k < end && (ts[k].t == T_MODAL || ts[k].t == T_BE || ts[k].t == T_HAVE || ts[k].t == T_DO)) return;
    if (k + 1 < end && (ts[k].lo == "and" || ts[k].lo == "or") && ts[k + 1].t == T_WORD && !ts[k + 1].cap) return;
    // "a deliberate but simplified representation": the phrase goes on past "but", so Y was an adjective
    if (k + 1 < end && (ts[k].lo == "but" || ts[k].lo == "yet") && ts[k + 1].t == T_WORD && !ts[k + 1].cap && !(k + 2 < end && ts[k + 2].t == T_PUNCT)) return;
    if (snp.ntype == N_CONCEPT && o.head == snp.head) return;  // "prices are net prices": a narrowing, not a kind
    if (snp.ntype == N_CONCEPT && snp.plural != o.plural && !one_of && !(o.det == "a" || o.det == "an")) return;
    // "Plants are complex organisms", "Laws are vehicles": said of a kind, but as often a figure of speech as a taxonomy
    // (measured on FineWeb-Edu, chains through them were mostly wrong), so not marked a kind's statement: only "a type of" is.
    // the complement says what the subject is ("Mumbai is the largest city in India"): it refers to no particular thing
    // a thing another name owns ("X is Pasteur's father"): one particular thing, not a kind
    if (o.poss) return;
    // "Leaders are severing ties": a bare -ing word after be, before a noun, is as much the verb (with its object) as a
    // modifier; the sentence does not say which, so it gives no kind
    if (o.det.empty() && o.words > 1 && !ts[o.first].cap && ts[o.first].lo.size() > 4 && ts[o.first].lo.compare(ts[o.first].lo.size() - 3, 3, "ing") == 0 &&
        !participle_adjective(ts[o.first].lo))
      return;
    // "was", "were": what things of the kind were, at a time (r - 1 is the copula)
    const bool past = r > 0 && (ts[r - 1].lo == "was" || ts[r - 1].lo == "were");
    if (says_no_kind(ts, o, snp, s, r, k, end, future, one_of, past)) return;
    // "Exceptions were mothers’ use of food": the owners of what is named ("mothers’"), not the thing
    if (k + 1 < end && (ts[k].w == "'" || ts[k].w == "\xE2\x80\x99") && ts[k + 1].t == T_WORD) return;
    if (neg && !denies_kind(ts, o, r, q, end)) return;
    Arg oa = name_arg(o);
    oa.particular = false;
    emit(s, R_IS_A, oa, neg, hedged, when);
    // "a city in Missouri", "a river in Africa": located_in
    if (k + 1 < end && (ts[k].lo == "in" || ts[k].lo == "on") && (s.ntype == N_PROPER || s.ambiguous) && place_head(o.head)) {
      NP pl = noun_phrase(ts, k + 1, end);
      // "the U.S. state of Missouri": the place is after "of"
      if (pl.a >= 0 && pl.b + 1 < end && ts[pl.b].lo == "of") { NP p2 = noun_phrase(ts, pl.b + 1, end); if (p2.a >= 0 && p2.ntype == N_PROPER) pl = p2; }
      if (pl.a >= 0 && pl.ntype == N_PROPER) emit(s, R_LOCATED_IN, name_arg(pl), neg, hedged, when);
    }
  }
  // NP have ...: "has a population of N", "has four chambers", "has an area of N"
  void have(const std::vector<Tok>& ts, const Arg& s, int r, int end, bool neg, bool hedged, int32_t when) {
    int q = r;
    while (q < end && (ts[q].t == T_ADV || ts[q].t == T_NEG)) { if (ts[q].t == T_NEG && !(q + 1 < end && limiter(ts[q + 1].lo))) neg = true; q++; }
    if (q >= end) return;
    if (ts[q].num) {
      // "has four chambers": a count of parts, of a named thing or a kind
      Arg v;
      const int n = value_at(ts, q, end, v);
      if (n && !v.unit && v.value >= 2 && v.value < 1e5 && v.value == std::floor(v.value)) {
        NP o = noun_phrase(ts, q + n, end);
        if (good_object(ts, o, end) && o.plural && o.det.empty() && o.ntype == N_CONCEPT && (o.b == end || ts[o.b].t == T_PUNCT || ts[o.b].t == T_CONJ || ts[o.b].lo == "in" || ts[o.b].t == T_WH))
          emit(s, R_HAS_PART, name_arg(o), neg, hedged, when, (uint32_t)v.value);
      }
      return;
    }
    NP o = noun_phrase(ts, q, end);
    if (o.a < 0 || o.pron || s.ntype != N_PROPER) return;
    const int k = o.b;
    if (k + 1 < end && ts[k].lo == "of") {
      const std::string& h = o.head;
      const char* at = h == "population" ? "population" : h == "area" ? "area" : h == "length" ? "length" : h == "height" ? "height" :
                       h == "depth" ? "depth" : h == "diameter" ? "diameter" : h == "elevation" ? "elevation" : h == "width" ? "width" : nullptr;
      if (at) {
        int p = k + 1;
        while (p < end && (ts[p].t == T_ADV || ts[p].lo == "about" || ts[p].lo == "around" || ts[p].lo == "over" || ts[p].lo == "approximately" || ts[p].lo == "nearly")) p++;
        Arg v;
        if (value_at(ts, p, end, v) && (v.unit || !strcmp(at, "population"))) {
          v.attr = attr_code(at);
          if (!strcmp(at, "population") && !v.unit) v.unit = unit_code("person");
          emit(s, R_QUANTITY, v, neg, hedged, when);
        }
      }
    }
  }
  // NP VERB ...
  void verb(const std::vector<Tok>& ts, const Arg& s, const NP& snp, const VG& g, int end, bool neg, int32_t when) {
    const VerbSpec& v = kLex.specs[g.spec];
    const std::string lemma = v.lemma;
    int k = g.b;
    while (k < end && ts[k].t == T_ADV && !ts[k].cap) k++;
    const bool hedged = g.hedged;
    if (g.passive) {
      // "was founded by X [in Y]", "is located in X", "was born in X on DATE", "is made of X", "is known as X"
      int pps = 0;
      for (int guard = 0; guard < 4 && k < end; guard++) {
        const std::string prep = ts[k].lo;
        if (ts[k].t != T_PREP && ts[k].t != T_TO) break;
        int32_t yy = 0;
        if (pps >= 1 && prep != "by" && !(k + 1 < end && (year_tok(ts[k + 1], yy) || month_of(ts[k + 1].lo)))) break;
        Arg d;
        const int dn = date_at(ts, k + 1, end, d);
        if (dn) {
          if (lemma == "bear" && (prep == "in" || prep == "on")) emit(s, R_BORN, d, neg, hedged, 0);
          else if (lemma == "die" && (prep == "in" || prep == "on")) emit(s, R_DIED, d, neg, hedged, 0);
          when = d.year;
          k += 1 + dn;
          if (k < end && ts[k].w == ",") k++;
          continue;
        }
        int stop = k + 1;
        std::vector<NP> os = objects(ts, k + 1, end, &stop);
        if (os.empty()) break;
        pps++;
        for (auto& o : os) {
          if (!good_object(ts, o, end)) continue;
          const Arg oa = name_arg(o);
          if (prep == "by" && v.direct != R_NONE && v.direct != R_IS_A) { emit(oa, v.direct, s, neg, hedged, when); continue; }
          bool rev;
          const uint16_t rel = prep_rel(v, prep, rev);
          if (rel == R_NONE) continue;
          if (rel == R_IS_A && !kind_complement(o, snp, false)) continue;
          if (rel == R_IS_A && says_no_kind(ts, o, snp, s, o.a, o.b, end, g.future, false)) continue;  // "is regarded as the great teacher"
          // "Twigs are used as toothbrushes", "Tall grasses serve as a refuge", "The DNA was used as a template", "Craft served
          // as a delegate": a role a thing is put to or plays for a while, not its kind
          if (rel == R_IS_A && (lemma == "use" || lemma == "serve")) continue;
          if (rel == R_IS_A && neg && !denies_kind(ts, o, g.verb + 1, g.verb + 1, end)) continue;  // "is not used just as a last resort"
          if (rev) emit(oa, rel, s, neg, hedged, when); else emit(s, rel, oa, neg, hedged, when);
        }
        k = stop;
        if (k < end && ts[k].w == ",") k++;
      }
      return;
    }
    // active: "X invented Y", "X consists of Y", "X leads to Y", "X flows into Y", "X became Y"
    uint16_t rel = v.direct;
    bool rev = false;
    if (k < end && (ts[k].t == T_PREP || ts[k].t == T_TO)) {
      bool r2;
      const uint16_t pr = prep_rel(v, ts[k].lo, r2);
      if (pr != R_NONE) { rel = pr; rev = r2; k++; }
      else {
        // "died in 1799"
        Arg d;
        if (lemma == "die" && (ts[k].lo == "in" || ts[k].lo == "on") && date_at(ts, k + 1, end, d)) emit(s, R_DIED, d, neg, hedged, 0);
        return;
      }
    }
    if (rel == R_NONE) return;
    int stop = k;
    std::vector<NP> os = objects(ts, k, end, &stop);
    // a trailing date: "in 1876"
    int32_t w2 = when;
    for (int p = stop; p + 1 < end && p < stop + 6; p++)
      if (ts[p].lo == "in" || ts[p].lo == "on") { Arg d; if (date_at(ts, p + 1, end, d)) { w2 = d.year; break; } }
    for (auto& o : os) {
      if (!good_object(ts, o, end)) continue;
      if (rel == R_IS_A && !kind_complement(o, snp, false)) continue;
      if (rel == R_IS_A && says_no_kind(ts, o, snp, s, o.a, o.b, end, g.future, false)) continue;
      if (rel == R_IS_A && (lemma == "use" || lemma == "serve")) continue;
      if (rel == R_IS_A && neg && !denies_kind(ts, o, g.verb + 1, g.verb + 1, end)) continue;
      if ((rel == R_CAUSES || rel == R_PREVENTS) && o.b < end && ts[o.b].t == T_TO) continue;  // "causes the oil to pass"
      const Arg oa = name_arg(o);
      // "X includes Y", "Ys include Z", "Y belongs to X": Y is among X (a kind, a part or a member: "symptoms include fever",
      // "meetings include refreshments"; the words do not say which, so the reader states only that); "X owns Y": a possession
      if (lemma == "include") { if (rev) emit(s, R_MEMBER_OF, oa, neg, hedged, w2); else emit(oa, R_MEMBER_OF, s, neg, hedged, w2); continue; }
      if (lemma == "belong") { if (rev) emit(oa, R_MEMBER_OF, s, neg, hedged, w2); else emit(s, R_MEMBER_OF, oa, neg, hedged, w2); continue; }
      // "X became Y" states a change: one thing came to be one of a kind ("Ford became a company"); of a kind it says what
      // some of its things turn into ("a star becomes a supernova", "the tadpole becomes a frog"), not what the kind is
      if (lemma == "become" && s.kind_name && !s.ambiguous) continue;
      if (rev) emit(oa, rel, s, neg, hedged, w2); else emit(s, rel, oa, neg, hedged, w2);
    }
    // "converts A into B": B is produced
    if (rel == R_CONVERTS && stop + 1 < end && ts[stop].lo == "into") {
      NP b = noun_phrase(ts, stop + 1, end);
      if (good_object(ts, b, end)) emit(s, R_PRODUCES, name_arg(b), neg, hedged, w2);
    }
  }
};

std::vector<Fact> extract(const std::string& text) {
  // which words the text writes capitalized inside a sentence, and which in lower case
  Caps caps;
  {
    bool start = true;
    size_t i = 0;
    while (i < text.size()) {
      const unsigned char c = (unsigned char)text[i];
      if (isalpha(c)) {
        size_t j = i;
        while (j < text.size() && (isalnum((unsigned char)text[j]) || text[j] == '-' || text[j] == '\'')) j++;
        if (!start && j - i >= 2 && j - i <= 40) {
          std::string w = lower(text.substr(i, j - i));
          if (w.size() > 3 && w.compare(w.size() - 2, 2, "'s") == 0) w.resize(w.size() - 2);
          else if (w.size() > 2 && w.back() == '\'') w.pop_back();
          (isupper(c) ? caps.upper : caps.lower).insert(std::move(w));
        }
        start = false;
        i = j;
        continue;
      }
      if (c == '.' || c == '!' || c == '?' || c == '\n' || c == ':' || c == '"' || c == '(') start = true;
      i++;
    }
  }
  t_caps = &caps;
  std::vector<Fact> out;
  Reader rd(out);
  for (const Sent& s : sentences(text)) rd.sentence(text, s);
  t_caps = nullptr;
  return out;
}

// ---------------------------------------------------------------- display and wire (for a part's facts handed between threads)
std::string num_str(double v) {
  char b[40];
  if (v == std::floor(v) && std::fabs(v) < 1e15) snprintf(b, sizeof b, "%.0f", v);
  else snprintf(b, sizeof b, "%.6g", v);
  return b;
}
std::string arg_str(const Arg& a) {
  if (a.kind == A_NAME) return a.name;
  if (a.kind == A_VALUE) return std::string(a.attr ? kAttrs[a.attr] : "") + (a.attr ? " " : "") + num_str(a.value) + (a.unit ? std::string(" ") + kUnits[a.unit] : "");
  if (a.kind == A_DATE) {
    char b[32];
    if (a.month && a.day) snprintf(b, sizeof b, "%d-%02d-%02d", a.year, a.month, a.day);
    else if (a.month) snprintf(b, sizeof b, "%d-%02d", a.year, a.month);
    else snprintf(b, sizeof b, "%d", a.year);
    return b;
  }
  return "";
}
std::string fact_str(const Fact& f) {
  std::string o = arg_str(f.s) + " " + (f.neg ? "not " : "") + (f.hedged ? "may " : "") + rel_name(f.rel) + " " + arg_str(f.o);
  if (f.count) o += " (" + std::to_string(f.count) + ")";
  if (f.year) o += " [" + std::to_string(f.year) + "]";
  return o;
}
void put_u(std::string& o, uint64_t v) { while (v >= 0x80) { o += (char)(v | 0x80); v >>= 7; } o += (char)v; }
uint64_t get_u(const std::string& s, size_t& i) {
  uint64_t v = 0; int sh = 0;
  while (i < s.size()) { const uint8_t c = (uint8_t)s[i++]; v |= (uint64_t)(c & 0x7f) << sh; if (!(c & 0x80)) break; sh += 7; if (sh > 63) break; }
  return v;
}
void put_s(std::string& o, const std::string& s) { put_u(o, s.size()); o += s; }
std::string get_s(const std::string& s, size_t& i) { const size_t n = (size_t)get_u(s, i); if (i + n > s.size()) { i = s.size(); return ""; } std::string r = s.substr(i, n); i += n; return r; }
uint64_t zz(int64_t v) { return (uint64_t)((v << 1) ^ (v >> 63)); }
int64_t unzz(uint64_t v) { return (int64_t)(v >> 1) ^ -(int64_t)(v & 1); }
void put_arg(std::string& o, const Arg& a) {
  o += (char)a.kind;
  if (a.kind == A_NAME) { o += (char)(a.kind_name ? 1 : 0); put_s(o, a.name); }  // whether it names a kind; how the reader told is its own
  else if (a.kind == A_VALUE) { char b[8]; memcpy(b, &a.value, 8); o.append(b, 8); o += (char)a.unit; o += (char)a.attr; }
  else if (a.kind == A_DATE) { put_u(o, zz(a.year)); o += (char)a.month; o += (char)a.day; }
}
bool get_arg(const std::string& s, size_t& i, Arg& a) {
  if (i >= s.size()) return false;
  a.kind = (uint8_t)s[i++];
  if (a.kind == A_NAME) { if (i >= s.size()) return false; a.kind_name = s[i++] == 1; a.name = get_s(s, i); }
  else if (a.kind == A_VALUE) { if (i + 10 > s.size()) return false; memcpy(&a.value, s.data() + i, 8); i += 8; a.unit = (uint8_t)s[i++]; a.attr = (uint8_t)s[i++]; }
  else if (a.kind == A_DATE) { a.year = (int32_t)unzz(get_u(s, i)); if (i + 2 > s.size()) return false; a.month = (uint8_t)s[i++]; a.day = (uint8_t)s[i++]; }
  return true;
}
std::string encode(const std::vector<Fact>& fs) {
  std::string o;
  put_u(o, fs.size());
  for (auto& f : fs) {
    put_arg(o, f.s); put_u(o, f.rel); put_arg(o, f.o);
    o += (char)((f.neg ? 1 : 0) | (f.hedged ? 2 : 0));
    put_u(o, zz(f.year)); put_u(o, f.count); put_u(o, f.off); put_u(o, f.len); put_u(o, f.line);
  }
  return o;
}
std::vector<Fact> decode(const std::string& s) {
  std::vector<Fact> v;
  size_t i = 0;
  const uint64_t n = get_u(s, i);
  for (uint64_t k = 0; k < n && i < s.size(); k++) {
    Fact f;
    if (!get_arg(s, i, f.s)) break;
    f.rel = (uint16_t)get_u(s, i);
    if (!get_arg(s, i, f.o) || i >= s.size()) break;
    const uint8_t fl = (uint8_t)s[i++];
    f.neg = fl & 1; f.hedged = fl & 2;
    f.year = (int32_t)unzz(get_u(s, i)); f.count = (uint32_t)get_u(s, i);
    f.off = (uint32_t)get_u(s, i); f.len = (uint32_t)get_u(s, i); f.line = (uint32_t)get_u(s, i);
    v.push_back(std::move(f));
  }
  return v;
}

}  // namespace pr
