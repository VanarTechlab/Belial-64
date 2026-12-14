#include "utils/language.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#ifdef USE_SDL3
#include <SDL3/SDL_timer.h>

#else
#include <SDL.h>

#ifdef USE_SDL1
#include "utils/sdl2_to_1_2_backports.h"
#endif
#endif

#include <ankerl/unordered_dense.h>
#include <function_ref.hpp>

#include "engine/assets.hpp"
#include "options.h"
#include "utils/algorithm/container.hpp"
#include "utils/endian_swap.hpp"
#include "utils/file_util.h"
#include "utils/log.hpp"
#include "utils/paths.h"
#include "utils/string_view_hash.hpp"
#include "utils/str_cat.hpp"
#include <algorithm>

#define MO_MAGIC 0x950412de

std::string forceLocale;

namespace {

using namespace devilution;

// Translations normally come in ".gmo" files.
// We also support ".mo" because that is what poedit generates
// and what translators use to test their work.
constexpr std::array<const char *, 2> Extensions { ".mo", ".gmo" };

std::unique_ptr<char[]> translationKeys;
std::unique_ptr<char[]> translationValues;

using TranslationRef = uint32_t;

std::vector<ankerl::unordered_dense::map<const char *, TranslationRef, StringViewHash, StringViewEquals>> translation = { {}, {} };

constexpr uint32_t TranslationRefOffsetBits = 19;
constexpr uint32_t TranslationRefSizeBits = 32 - TranslationRefOffsetBits; // 13
constexpr uint32_t TranslationRefSizeMask = (1 << TranslationRefSizeBits) - 1;

TranslationRef EncodeTranslationRef(uint32_t offset, uint32_t size)
{
	return (offset << TranslationRefSizeBits) | size;
}

std::string_view GetTranslation(TranslationRef ref)
{
	return { &translationValues[ref >> TranslationRefSizeBits], ref & TranslationRefSizeMask };
}

#ifdef __N64__
// f2v74: la traduccion vive en el cartucho; en la RAM solo un indice (hash de la clave -> posicion) y
// los textos que se van usando (antes ~300 KiB con el archivo entero en la RAM).
extern "C" uint32_t n64_lang_to_cart(const char *path);
extern "C" void n64_lang_read(void *dst, uint32_t off, uint32_t len);
// LM1 (B): indice ya hecho al armar la ROM (archivo es.lix del rompak); 0 si no esta
extern "C" uint32_t n64_lang_idx_open(void);
extern "C" void n64_lang_idx_read(void *dst, uint32_t off, uint32_t len);
// MJ26: hash de 32 bits (12 bytes por texto en vez de 16; con ~2200 textos no hay choques que importen)
struct N64LangEntry {
	uint32_t hash;
	uint32_t off;
	uint16_t len;
	uint8_t form;
};
std::vector<N64LangEntry> n64Lang;
std::vector<char *> n64LangCache;
std::vector<char *> n64LangHeap;
// MJ26: los textos usados van a bloques de 8 KiB que se piden segun hacen falta (antes 48 KiB de golpe al elegir
// el idioma, casi todo sin usar; con poca memoria en la mazmorra cada KiB cuenta)
constexpr size_t N64LangArenaSize = 8 * 1024;
std::vector<std::unique_ptr<char[]>> n64LangArenas;
char *n64LangArena = nullptr;
size_t n64LangArenaUsed = 0;
bool n64LangOn = false;

// LM1 (A): los textos largos (charlas de los aldeanos, libros, ayuda) no se guardan para siempre: quien los pide
// los copia enseguida (LoadText, WordWrapString), asi que se leen del cartucho a uno de dos bufer que se turnan.
constexpr uint16_t N64LangLongText = 256;
constexpr size_t N64LangLongSlot = 1408; // el mas largo de es.gmo: 1353 bytes
std::unique_ptr<char[]> n64LangLong;
unsigned n64LangLongNext = 0;

// LM1 (B): con el indice en la ROM, en la RAM solo quedan los cubos (que entradas empiezan en cada cubo) y una
// tabla pequena con los textos ya pedidos (tambien los que no estan, para no ir al cartucho en cada cuadro).
constexpr uint32_t N64LixMagic = 0x424C4958; // "BLIX"
constexpr unsigned N64LixBucketBits = 9;
struct N64LixHead {
	uint32_t magic;
	uint32_t version;
	uint32_t gmoSize;
	uint32_t gmoHash;
	uint32_t entries;
	uint32_t bucketBits;
	uint32_t maxLen;
	uint32_t reserved;
};
std::unique_ptr<uint16_t[]> n64LixBuckets;
uint32_t n64LixEntriesOff = 0;
bool n64LixOn = false;
enum : uint8_t {
	N64UsedEmpty = 0,
	N64UsedText = 1,  // val = puntero al texto en la RAM
	N64UsedMissing = 2,
	N64UsedLong = 3, // val = posicion en es.gmo (se vuelve a leer cada vez)
};
struct N64UsedEntry {
	uint32_t hash;
	uintptr_t val;
	uint16_t len;
	uint8_t form;
	uint8_t state;
};
std::unique_ptr<N64UsedEntry[]> n64Used;
uint32_t n64UsedCap = 0;
uint32_t n64UsedCount = 0;

uint32_t N64Hash(std::string_view s)
{
	uint32_t h = 2166136261u;
	for (const char c : s) {
		h ^= static_cast<uint8_t>(c);
		h *= 16777619u;
	}
	return h;
}
void N64LangClear()
{
	for (char *p : n64LangHeap)
		delete[] p;
	n64LangHeap = {};
	n64LangCache = {};
	n64LangArenas.clear();
	n64LangArenas.shrink_to_fit();
	n64LangArena = nullptr;
	n64LangArenaUsed = 0;
	n64Lang = {};
	n64LangLong = nullptr;
	n64LangLongNext = 0;
	n64LixBuckets = nullptr;
	n64LixOn = false;
	n64Used = nullptr;
	n64UsedCap = 0;
	n64UsedCount = 0;
	n64LangOn = false;
}
// copia un texto de es.gmo a la RAM para siempre (bloques de 8 KiB)
char *N64LangKeep(uint32_t off, uint16_t len)
{
	// f2v75: los textos van a un bloque propio para no trocear la memoria con miles de trozos pequenos
	char *p;
	if (len + 1u <= N64LangArenaSize && (n64LangArena == nullptr || n64LangArenaUsed + len + 1 > N64LangArenaSize)) {
		n64LangArenas.emplace_back(new (std::nothrow) char[N64LangArenaSize]);
		n64LangArena = n64LangArenas.back().get();
		n64LangArenaUsed = 0;
	}
	if (n64LangArena != nullptr && n64LangArenaUsed + len + 1 <= N64LangArenaSize) {
		p = n64LangArena + n64LangArenaUsed;
		n64LangArenaUsed += len + 1;
	} else {
		p = new char[len + 1];
		n64LangHeap.push_back(p);
	}
	n64_lang_read(p, off, len);
	p[len] = '\0';
	return p;
}
// LM1 (A): texto largo a uno de los dos bufer que se turnan (si no cabe, se guarda como antes)
std::string_view N64LangLongRead(uint32_t off, uint16_t len)
{
	if (len + 1u > N64LangLongSlot) {
		return { N64LangKeep(off, len), len };
	}
	if (n64LangLong == nullptr) {
		n64LangLong.reset(new (std::nothrow) char[2 * N64LangLongSlot]);
		if (n64LangLong == nullptr)
			return { N64LangKeep(off, len), len };
	}
	char *p = n64LangLong.get() + n64LangLongNext * N64LangLongSlot;
	n64LangLongNext ^= 1;
	n64_lang_read(p, off, len);
	p[len] = '\0';
	return { p, len };
}
bool N64FindOld(uint32_t h, unsigned form, std::string_view &out)
{
	auto it = std::lower_bound(n64Lang.begin(), n64Lang.end(), h, [](const N64LangEntry &e, uint32_t v) { return e.hash < v; });
	for (; it != n64Lang.end() && it->hash == h; ++it) {
		if (it->form != form)
			continue;
		if (it->len >= N64LangLongText) {
			out = N64LangLongRead(it->off, it->len);
			return true;
		}
		const size_t idx = static_cast<size_t>(it - n64Lang.begin());
		if (n64LangCache[idx] == nullptr)
			n64LangCache[idx] = N64LangKeep(it->off, it->len);
		out = std::string_view(n64LangCache[idx], it->len);
		return true;
	}
	return false;
}
N64UsedEntry *N64UsedSlot(N64UsedEntry *tbl, uint32_t cap, uint32_t h, uint8_t form)
{
	uint32_t i = (h ^ (form * 0x9E3779B9u)) & (cap - 1);
	while (tbl[i].state != N64UsedEmpty && !(tbl[i].hash == h && tbl[i].form == form))
		i = (i + 1) & (cap - 1);
	return &tbl[i];
}
// busca en el indice de la ROM: lee solo las entradas del cubo de este hash
bool N64LixLookup(uint32_t h, unsigned form, uint32_t &off, uint16_t &len)
{
	const uint32_t b = h >> (32 - N64LixBucketBits);
	const uint32_t first = n64LixBuckets[b];
	const uint32_t last = n64LixBuckets[b + 1];
	uint8_t buf[12 * 16];
	for (uint32_t i = first; i < last;) {
		const uint32_t n = std::min<uint32_t>(last - i, 16);
		n64_lang_idx_read(buf, n64LixEntriesOff + i * 12, n * 12);
		for (uint32_t k = 0; k < n; k++) {
			const uint8_t *e = buf + k * 12;
			const uint32_t eh = (uint32_t(e[0]) << 24) | (uint32_t(e[1]) << 16) | (uint32_t(e[2]) << 8) | e[3];
			if (eh == h && e[10] == form) {
				off = (uint32_t(e[4]) << 24) | (uint32_t(e[5]) << 16) | (uint32_t(e[6]) << 8) | e[7];
				len = static_cast<uint16_t>((e[8] << 8) | e[9]);
				return true;
			}
		}
		i += n;
	}
	return false;
}
bool N64FindLix(uint32_t h, unsigned form, std::string_view &out)
{
	if (n64UsedCount + 1 > n64UsedCap * 3 / 4) {
		// la tabla crece al doble (empieza en 256 entradas = 3 KiB)
		const uint32_t cap = n64UsedCap ? n64UsedCap * 2 : 256;
		std::unique_ptr<N64UsedEntry[]> tbl(new (std::nothrow) N64UsedEntry[cap]());
		if (tbl != nullptr) {
			for (uint32_t i = 0; i < n64UsedCap; i++)
				if (n64Used[i].state != N64UsedEmpty)
					*N64UsedSlot(tbl.get(), cap, n64Used[i].hash, n64Used[i].form) = n64Used[i];
			n64Used = std::move(tbl);
			n64UsedCap = cap;
		} else if (n64UsedCount + 1 >= n64UsedCap) {
			// sin memoria y sin sitio: se busca sin recordar
			uint32_t off;
			uint16_t len;
			if (!N64LixLookup(h, form, off, len))
				return false;
			out = N64LangLongRead(off, len); // (no se guarda; se turna con los textos largos)
			return true;
		}
	}
	N64UsedEntry *e = N64UsedSlot(n64Used.get(), n64UsedCap, h, static_cast<uint8_t>(form));
	if (e->state == N64UsedEmpty) {
		uint32_t off = 0;
		uint16_t len = 0;
		e->hash = h;
		e->form = static_cast<uint8_t>(form);
		if (!N64LixLookup(h, form, off, len)) {
			e->state = N64UsedMissing;
		} else if (len >= N64LangLongText) {
			e->state = N64UsedLong;
			e->val = off;
			e->len = len;
		} else {
			e->state = N64UsedText;
			e->val = reinterpret_cast<uintptr_t>(N64LangKeep(off, len));
			e->len = len;
		}
		n64UsedCount++;
	}
	switch (e->state) {
	case N64UsedText:
		out = std::string_view(reinterpret_cast<const char *>(e->val), e->len);
		return true;
	case N64UsedLong:
		out = N64LangLongRead(static_cast<uint32_t>(e->val), e->len);
		return true;
	default:
		return false;
	}
}
bool N64Find(std::string_view key, unsigned form, std::string_view &out)
{
	const uint32_t h = N64Hash(key);
	return n64LixOn ? N64FindLix(h, form, out) : N64FindOld(h, form, out);
}
// LM1 (B): usar el indice de la ROM si es de este mismo es.gmo
bool N64LixInit(uint32_t gmoSize)
{
	const uint32_t lixSize = n64_lang_idx_open();
	if (lixSize < sizeof(N64LixHead))
		return false;
	N64LixHead hd;
	n64_lang_idx_read(&hd, 0, sizeof(hd)); // la N64 es big endian como el archivo
	if (hd.magic != N64LixMagic || hd.version != 1 || hd.bucketBits != N64LixBucketBits || hd.gmoSize != gmoSize) {
		LogInfo("Idioma: indice de la ROM no vale (magic {:x}, gmo {} / {})", hd.magic, hd.gmoSize, gmoSize);
		return false;
	}
	const uint32_t nb = (1u << N64LixBucketBits) + 1;
	if (sizeof(hd) + nb * 2 + hd.entries * 12 > lixSize)
		return false;
	// el hash de todo es.gmo (FNV-1a), para no usar un indice de otro archivo
	{
		uint32_t g = 2166136261u;
		uint8_t buf[2048];
		for (uint32_t pos = 0; pos < gmoSize; pos += sizeof(buf)) {
			const uint32_t n = std::min<uint32_t>(sizeof(buf), gmoSize - pos);
			n64_lang_read(buf, pos, n);
			for (uint32_t i = 0; i < n; i++) {
				g ^= buf[i];
				g *= 16777619u;
			}
		}
		if (g != hd.gmoHash) {
			LogInfo("Idioma: indice de la ROM es de otro es.gmo ({:x} / {:x})", hd.gmoHash, g);
			return false;
		}
	}
	n64LixBuckets.reset(new (std::nothrow) uint16_t[nb]);
	if (n64LixBuckets == nullptr)
		return false;
	n64_lang_idx_read(n64LixBuckets.get(), sizeof(hd), nb * 2);
	n64LixEntriesOff = sizeof(hd) + ((nb * 2 + 15u) & ~15u);
	n64LixOn = true;
	return true;
}
#endif

} // namespace

namespace {

struct MoHead {
	uint32_t magic;
	struct {
		uint16_t major;
		uint16_t minor;
	} revision;

	uint32_t nbMappings;
	uint32_t srcOffset;
	uint32_t dstOffset;
};

void SwapLE(MoHead &head)
{
	head.magic = Swap32LE(head.magic);
	head.revision.major = Swap16LE(head.revision.major);
	head.revision.minor = Swap16LE(head.revision.minor);
	head.nbMappings = Swap32LE(head.nbMappings);
	head.srcOffset = Swap32LE(head.srcOffset);
	head.dstOffset = Swap32LE(head.dstOffset);
}

struct MoEntry {
	uint32_t length;
	uint32_t offset;
};

void SwapLE(MoEntry &entry)
{
	entry.length = Swap32LE(entry.length);
	entry.offset = Swap32LE(entry.offset);
}

std::string_view TrimLeft(std::string_view str)
{
	str.remove_prefix(std::min(str.find_first_not_of(" \t"), str.size()));
	return str;
}

std::string_view TrimRight(std::string_view str)
{
	str.remove_suffix(str.size() - (str.find_last_not_of(" \t") + 1));
	return str;
}

/** plural=(n != 1); */
int PluralIfNotOne(int n)
{
	return n != 1 ? 1 : 0;
}

// English, Danish, Spanish, Italian, Swedish
unsigned PluralForms = 2;
tl::function_ref<int(int n)> GetLocalPluralId = PluralIfNotOne;

/**
 * Match plural=(n != 1);"
 */
void SetPluralForm(std::string_view expression)
{
	const std::string_view key = "plural=";
	const std::string_view::size_type keyPos = expression.find(key);
	if (keyPos == std::string_view::npos)
		return;
	expression.remove_prefix(keyPos + key.size());

	const std::string_view::size_type semicolonPos = expression.find(';');
	if (semicolonPos != std::string_view::npos) {
		expression.remove_suffix(expression.size() - semicolonPos);
	}

	expression = TrimLeft(TrimRight(expression));

	// ko, zh_CN, zh_TW
	if (expression == "0") {
		GetLocalPluralId = [](int /*n*/) -> int { return 0; };
		return;
	}

	// en, bg, da, de, es, fi, it, sv
	if (expression == "(n != 1)") {
		GetLocalPluralId = PluralIfNotOne;
		return;
	}

	// fr, pt_BR
	if (expression == "(n > 1)") {
		GetLocalPluralId = [](int n) -> int { return n > 1 ? 1 : 0; };
		return;
	}

	// be, hr, ru
	if (expression == "(n%10==1 && n%100!=11 ? 0 : n%10>=2 && n%10<=4 && (n%100<12 || n%100>14) ? 1 : 2)") {
		GetLocalPluralId = [](int n) -> int {
			if (n % 10 == 1 && n % 100 != 11)
				return 0;
			if (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14))
				return 1;
			return 2;
		};
		return;
	}

	// pl
	if (expression == "(n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<12 || n%100>14) ? 1 : 2)") {
		GetLocalPluralId = [](int n) -> int {
			if (n == 1)
				return 0;
			if (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14))
				return 1;
			return 2;
		};
		return;
	}

	// ro
	if (expression == "(n==1 ? 0 : n==0 || (n!=1 && n%100>=1 && n%100<=19) ? 1 : 2)") {
		GetLocalPluralId = [](int n) -> int {
			if (n == 1)
				return 0;
			if (n == 0 || (n != 1 && n % 100 >= 1 && n % 100 <= 19))
				return 1;
			return 2;
		};
		return;
	}

	// cs
	if (expression == "(n==1) ? 0 : (n>=2 && n<=4) ? 1 : 2") {
		GetLocalPluralId = [](int n) -> int {
			if (n == 1)
				return 0;
			if (n >= 2 && n <= 4)
				return 1;
			return 2;
		};
		return;
	}

	LogError("Unknown plural expression: '{}'", expression);
}

/**
 * Parse "nplurals=2;"
 */
void ParsePluralForms(std::string_view string)
{
	const std::string_view pluralsKey = "nplurals";
	const std::string_view::size_type pluralsPos = string.find(pluralsKey);
	if (pluralsPos == std::string_view::npos)
		return;
	string.remove_prefix(pluralsPos + pluralsKey.size());

	const std::string_view::size_type eqPos = string.find('=');
	if (eqPos == std::string_view::npos)
		return;

	const std::string_view value = string.substr(eqPos + 1);
	if (value.empty() || value[0] < '0')
		return;

	const unsigned nplurals = value[0] - '0';
	if (nplurals == 0)
		return;

	PluralForms = nplurals;

	SetPluralForm(value);
}

void ParseMetadata(std::string_view metadata)
{
	std::string_view::size_type delim;

	while (!metadata.empty() && ((delim = metadata.find(':')) != std::string_view::npos)) {
		const std::string_view key = TrimLeft(std::string_view(metadata.data(), delim));
		std::string_view val = TrimLeft(std::string_view(metadata.data() + delim + 1, metadata.size() - delim - 1));

		if ((delim = val.find('\n')) != std::string_view::npos) {
			val = std::string_view(val.data(), delim);
			metadata.remove_prefix(val.data() - metadata.data() + val.size() + 1);
		} else {
			metadata.remove_prefix(metadata.size());
		}

		// Match "Plural-Forms: nplurals=2; plural=(n != 1);"
		if (key == "Plural-Forms") {
			ParsePluralForms(val);
			break;
		}
	}
}

bool ReadEntry(AssetHandle &handle, const MoEntry &e, char *result)
{
	if (!handle.seek(e.offset))
		return false;
	result[e.length] = '\0';
	return handle.read(result, e.length);
}

bool CopyData(void *dst, const std::byte *data, size_t dataSize, size_t offset, size_t length)
{
	if (offset + length > dataSize)
		return false;
	memcpy(dst, data + offset, length);
	return true;
}

bool ReadEntry(const std::byte *data, size_t dataSize, const MoEntry &e, char *result)
{
	if (!CopyData(result, data, dataSize, e.offset, e.length))
		return false;
	result[e.length] = '\0';
	return true;
}

} // namespace

std::string_view LanguageParticularTranslate(std::string_view context, std::string_view message)
{
	constexpr const char Glue = '\004';

	std::string key = std::string(context);
	key.reserve(key.size() + 1 + message.size());
	key += Glue;
	key.append(message);

#ifdef __N64__
	if (n64LangOn) {
		std::string_view r;
		return N64Find(key, 0, r) ? r : message;
	}
#endif
	auto it = translation[0].find(key.c_str());
	if (it == translation[0].end()) {
		return message;
	}

	return GetTranslation(it->second);
}

std::string_view LanguagePluralTranslate(const char *singular, std::string_view plural, int count)
{
	const int n = GetLocalPluralId(count);
#ifdef __N64__
	if (n64LangOn) {
		std::string_view r;
		if (N64Find(singular, static_cast<unsigned>(n), r))
			return r;
		return count != 1 ? plural : std::string_view(singular);
	}
#endif

	auto it = translation[n].find(singular);
	if (it == translation[n].end()) {
		if (count != 1)
			return plural;
		return singular;
	}

	return GetTranslation(it->second);
}

#ifdef __N64__
namespace {
// MJ25: textos de Belial 64 que no estan en es.gmo (rehacerlo cambiaria el disco grande de la ROM)
std::string_view N64ExtraEs(std::string_view key)
{
	static const char *const tbl[][2] = {
		{ "Player 2", "Jugador 2" },
		{ "Player 2 must choose a different hero.", "El jugador 2 debe elegir otro h\xC3\xA9roe." },
		{ "Save Type", "Tipo de guardado" },
		{ "Save to cartridge", "Guardar en el cartucho" },
		{ "On: games are saved on the cartridge (needs FlashRAM or SRAM). Off: on the Controller Pak in controller 1. Heroes can be copied from one to the other in the hero selection.",
		    "S\xC3\xAD: las partidas se guardan en el cartucho (necesita FlashRAM o SRAM). No: en el Memory Pak del mando 1. Los h\xC3\xA9roes se pueden copiar de uno a otro al elegir h\xC3\xA9roe." },
	};
	for (const auto &e : tbl)
		if (key == e[0])
			return e[1];
	return {};
}
} // namespace
#endif

std::string_view LanguageTranslate(const char *key)
{
#ifdef __N64__
	if (n64LangOn) {
		std::string_view r;
		if (N64Find(key, 0, r))
			return r;
		const std::string_view extra = N64ExtraEs(key);
		return extra.empty() ? std::string_view(key) : extra;
	}
#endif
	auto it = translation[0].find(key);
	if (it == translation[0].end()) {
		return key;
	}

	return GetTranslation(it->second);
}

bool HasTranslation(const std::string &locale)
{
	if (locale == "en") {
		// the base translation is en (really en_US). No translation file will be present for this code but we want
		//  the check to succeed to prevent further searches.
		return true;
	}

	return c_any_of(Extensions, [locale](const char *extension) {
		return FindAsset((locale + extension).c_str()).ok();
	});
}

std::string_view GetLanguageCode()
{
	if (!forceLocale.empty())
		return forceLocale;
	return *GetOptions().Language.code;
}

void LanguageInitialize()
{
	translation = { {}, {} };
	translationKeys = nullptr;
	translationValues = nullptr;
#ifdef __N64__
	forceLocale.clear(); // f2v72: un fallo anterior dejaba el ingles forzado para siempre
	N64LangClear();
#endif

	const std::string lang(GetLanguageCode());
#ifdef __N64__
	LogInfo("Idioma: {}", lang);
#endif

	if (lang == "en") {
		// English does not have a translation file.
		GetLocalPluralId = PluralIfNotOne;
		return;
	}

	if (IsSmallFontTall() && !HaveExtraFonts()) {
		UiErrorOkDialog(
		    "Missing fonts.mpq",
		    StrCat("fonts.mpq is required for locale \"",
		        GetLanguageCode(),
		        "\"\n\n"
		        "Please download fonts.mpq from:\n"
		        "github.com/diasurgical/\ndevilutionx-assets/releases"));
		forceLocale = "en";
		GetLocalPluralId = PluralIfNotOne;
		return;
	}

#ifdef __N64__
	{
		// f2v74: copiar el .gmo al cartucho y quedarse solo con un indice en la RAM
		const uint32_t t0 = SDL_GetTicks();
		const std::string full = StrCat(paths::AssetsPath(), lang, ".gmo");
		const uint32_t size = n64_lang_to_cart(full.c_str());
		MoHead head {};
		if (size >= sizeof(MoHead)) {
			n64_lang_read(&head, 0, sizeof(MoHead));
			SwapLE(head);
		}
		if (size >= sizeof(MoHead) && head.magic == MO_MAGIC && head.nbMappings > 1
		    && head.srcOffset + head.nbMappings * sizeof(MoEntry) <= size && head.dstOffset + head.nbMappings * sizeof(MoEntry) <= size) {
			std::vector<MoEntry> src(head.nbMappings);
			std::vector<MoEntry> dst(head.nbMappings);
			n64_lang_read(src.data(), head.srcOffset, head.nbMappings * sizeof(MoEntry));
			n64_lang_read(dst.data(), head.dstOffset, head.nbMappings * sizeof(MoEntry));
			for (uint32_t i = 0; i < head.nbMappings; i++) {
				SwapLE(src[i]);
				SwapLE(dst[i]);
			}
			{
				std::string meta(dst[0].length, '\0');
				n64_lang_read(meta.data(), dst[0].offset, dst[0].length);
				ParseMetadata(meta);
			}
			translation.resize(PluralForms);
			for (unsigned i = 0; i < PluralForms; i++)
				translation[i] = {};
			if (N64LixInit(size)) {
				n64LangOn = true;
				LogInfo("Idioma: {} en el cartucho con el indice de la ROM ({} KiB en la RAM), {} ms", lang, ((1u << N64LixBucketBits) + 1) * 2 / 1024, SDL_GetTicks() - t0);
				return;
			}
			n64Lang.reserve(head.nbMappings + 64);
			std::string key;
			std::string value;
			for (uint32_t i = 1; i < head.nbMappings; i++) {
				if (src[i].offset + src[i].length > size || dst[i].offset + dst[i].length > size)
					continue;
				key.assign(src[i].length, '\0');
				n64_lang_read(key.data(), src[i].offset, src[i].length);
				const size_t keyEnd = key.find('\0'); // la forma plural de la clave no cuenta
				const uint32_t h = N64Hash(std::string_view(key).substr(0, keyEnd));
				value.assign(dst[i].length, '\0');
				n64_lang_read(value.data(), dst[i].offset, dst[i].length);
				size_t pos = 0;
				for (unsigned j = 0; j < PluralForms && pos <= value.size(); j++) {
					size_t end = value.find('\0', pos);
					if (end == std::string::npos)
						end = value.size();
					n64Lang.push_back({ h, dst[i].offset + static_cast<uint32_t>(pos), static_cast<uint16_t>(end - pos), static_cast<uint8_t>(j) });
					if (end >= value.size())
						break;
					pos = end + 1;
				}
			}
			std::sort(n64Lang.begin(), n64Lang.end(), [](const N64LangEntry &a, const N64LangEntry &b) { return a.hash != b.hash ? a.hash < b.hash : a.form < b.form; });
			n64Lang.shrink_to_fit();
			n64LangCache.assign(n64Lang.size(), nullptr);
			n64LangOn = true;
			LogInfo("Idioma: {} en el cartucho, {} textos, indice {} KiB, {} ms", lang, n64Lang.size(), n64Lang.size() * (sizeof(N64LangEntry) + sizeof(char *)) / 1024, SDL_GetTicks() - t0);
			return;
		}
		LogInfo("Idioma: no se pudo usar {} desde el cartucho; se carga en la RAM", full);
	}
#endif
	AssetHandle handle;
	const uint32_t loadTranslationsStart = SDL_GetTicks();

	std::string translationsPath;
	size_t fileSize;
	for (const char *ext : Extensions) {
		translationsPath = lang + ext;
		handle = OpenAsset(translationsPath.c_str(), fileSize);
		if (handle.ok())
			break;
	}
	if (!handle.ok()) {
#ifdef __N64__
		LogInfo("Idioma: no se encontro {}.gmo en assets (se queda en ingles)", lang);
#endif
		// Reset to English, which is always available:
		forceLocale = "en";
		GetLocalPluralId = PluralIfNotOne;
		return;
	}

#if defined(UNPACKED_MPQS) && defined(__N64__)
	const bool readWholeFile = true; // f2v73: leida de golpe (con miles de lecturas pequenas tardaba 6,5 s)
#elif defined(UNPACKED_MPQS)
	const bool readWholeFile = false;
#else
#ifdef USE_SDL3
	// In SDL3, we don't have a way to check if the handle is to an MPQ file.
	// Assume that it is.
	const bool readWholeFile = true;
#else
	// If reading from an MPQ, it is much faster to
	// load the whole file instead of seeking.
	const bool readWholeFile = handle.handle->type == SDL_RWOPS_UNKNOWN;
#endif
#endif

	std::unique_ptr<std::byte[]> data;
	if (readWholeFile) {
		data.reset(new std::byte[fileSize]);
		if (!handle.read(data.get(), fileSize))
			return;
		handle = {};
	}

	// Read header and do sanity checks
	MoHead head;
	if (readWholeFile
	        ? !CopyData(&head, data.get(), fileSize, 0, sizeof(MoHead))
	        : !handle.read(&head, sizeof(MoHead))) {
		return;
	}
	SwapLE(head);

	if (head.magic != MO_MAGIC) {
		return; // not a MO file
	}

	if (head.revision.major > 1 || head.revision.minor > 1) {
		return; // unsupported revision
	}

	// Read entries of source strings
	const std::unique_ptr<MoEntry[]> src { new MoEntry[head.nbMappings] };
	if (readWholeFile
	        ? !CopyData(src.get(), data.get(), fileSize, head.srcOffset, head.nbMappings * sizeof(MoEntry))
	        : !handle.seek(head.srcOffset) || !handle.read(src.get(), head.nbMappings * sizeof(MoEntry))) {
		return;
	}
	for (size_t i = 0; i < head.nbMappings; ++i) {
		SwapLE(src[i]);
	}

	// Read entries of target strings
	const std::unique_ptr<MoEntry[]> dst { new MoEntry[head.nbMappings] };
	if (readWholeFile
	        ? !CopyData(dst.get(), data.get(), fileSize, head.dstOffset, head.nbMappings * sizeof(MoEntry))
	        : !handle.seek(head.dstOffset) || !handle.read(dst.get(), head.nbMappings * sizeof(MoEntry))) {
		return;
	}
	for (size_t i = 0; i < head.nbMappings; ++i) {
		SwapLE(dst[i]);
	}

	// MO header
	if (src[0].length != 0) {
		return;
	}
	{
		auto headerValue = std::unique_ptr<char[]> { new char[dst[0].length + 1] };
		if (readWholeFile
		        ? !ReadEntry(data.get(), fileSize, dst[0], &headerValue[0])
		        : !ReadEntry(handle, dst[0], &headerValue[0])) {
			return;
		}
		ParseMetadata(&headerValue[0]);
	}

	translation.resize(PluralForms);
	for (unsigned i = 0; i < PluralForms; i++)
		translation[i] = {};

	// Read strings described by entries
	size_t keysSize = 0;
	size_t valuesSize = 0;
	for (uint32_t i = 1; i < head.nbMappings; i++) {
		keysSize += src[i].length + 1;
		valuesSize += dst[i].length + 1;
	}
	translationKeys = std::unique_ptr<char[]> { new char[keysSize] };
	translationValues = std::unique_ptr<char[]> { new char[valuesSize] };

	char *keyPtr = &translationKeys[0];
	char *valuePtr = &translationValues[0];
	translation[0].reserve(head.nbMappings - 1);
	for (uint32_t i = 1; i < head.nbMappings; i++) {
		if (readWholeFile
		        ? ReadEntry(data.get(), fileSize, src[i], keyPtr) && ReadEntry(data.get(), fileSize, dst[i], valuePtr)
		        : ReadEntry(handle, src[i], keyPtr) && ReadEntry(handle, dst[i], valuePtr)) {
			// Plural keys also have a plural form but it does not participate in lookup.
			// Plural values are \0-terminated.
			std::string_view value { valuePtr, dst[i].length + 1 };
			for (size_t j = 0; j < PluralForms && !value.empty(); j++) {
				const size_t formValueEnd = value.find('\0');
				translation[j].emplace(keyPtr, EncodeTranslationRef(static_cast<uint32_t>(value.data() - &translationValues[0]), static_cast<uint32_t>(formValueEnd)));
				value.remove_prefix(formValueEnd + 1);
			}

			keyPtr += src[i].length + 1;
			valuePtr += dst[i].length + 1;
		}
	}

	LogVerbose(StrCat("Loaded translations from ", translationsPath, " in ", SDL_GetTicks() - loadTranslationsStart, "ms"));
}
