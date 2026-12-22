#include "LanguageRegistry.h"

#include <Logging.h>
#include <PackedAsset.h>

#include <algorithm>
#include <array>
#include <mutex>

#include "HyphenationCommon.h"
#include "generated/hyph-be.trie.h"
#include "generated/hyph-bg.trie.h"
#include "generated/hyph-ca.trie.h"
#include "generated/hyph-cs.trie.h"
#include "generated/hyph-da.trie.h"
#include "generated/hyph-de.trie.h"
#include "generated/hyph-en.trie.h"
#include "generated/hyph-es.trie.h"
#include "generated/hyph-fi.trie.h"
#include "generated/hyph-fr.trie.h"
#include "generated/hyph-gl.trie.h"
#include "generated/hyph-hr.trie.h"
#include "generated/hyph-is.trie.h"
#include "generated/hyph-it.trie.h"
#include "generated/hyph-ku.trie.h"
#include "generated/hyph-la.trie.h"
#include "generated/hyph-lt.trie.h"
#include "generated/hyph-mn.trie.h"
#include "generated/hyph-nl.trie.h"
#include "generated/hyph-no.trie.h"
#include "generated/hyph-pl.trie.h"
#include "generated/hyph-pt.trie.h"
#include "generated/hyph-ru.trie.h"
#include "generated/hyph-sl.trie.h"
#include "generated/hyph-sq.trie.h"
#include "generated/hyph-sr.trie.h"
#include "generated/hyph-sv.trie.h"
#include "generated/hyph-tr.trie.h"
#include "generated/hyph-uk.trie.h"

namespace {

// Mongolian, Serbian, Belarusian and Bulgarian: also folds Cyrillic beyond the Russian/Ukrainian letters.
uint32_t toLowerExtendedCyrillic(const uint32_t cp) {
  if (((cp >= 0x0460 && cp <= 0x0480) || (cp >= 0x048A && cp <= 0x04BE) || (cp >= 0x04D0 && cp <= 0x052E)) &&
      cp % 2 == 0) {
    return cp + 1;
  }
  if (cp >= 0x04C1 && cp <= 0x04CD && cp % 2 == 1) return cp + 1;
  if (cp == 0x04C0) return 0x04CF;
  return toLowerCyrillic(cp);
}

uint32_t toLowerTurkish(const uint32_t cp) {
  if (cp == 'I') return 0x0131;
  if (cp == 0x0130) return 'i';
  return toLowerLatin(cp);
}

// English hyphenation patterns (3/3 minimum prefix/suffix length)
LanguageHyphenator englishHyphenator(en_patterns, isLatinLetter, toLowerLatin, 3, 3);
LanguageHyphenator frenchHyphenator(fr_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator germanHyphenator(de_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator russianHyphenator(ru_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator spanishHyphenator(es_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator italianHyphenator(it_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator swedishHyphenator(sv_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator ukrainianHyphenator(uk_patterns, isCyrillicLetter, toLowerCyrillic);
LanguageHyphenator polishHyphenator(pl_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator portugueseHyphenator(pt_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator belarusianHyphenator(be_patterns, isCyrillicLetter, toLowerExtendedCyrillic);
LanguageHyphenator bulgarianHyphenator(bg_patterns, isCyrillicLetter, toLowerExtendedCyrillic);
LanguageHyphenator catalanHyphenator(ca_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator czechHyphenator(cs_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator danishHyphenator(da_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator finnishHyphenator(fi_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator galicianHyphenator(gl_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator croatianHyphenator(hr_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator icelandicHyphenator(is_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator kurmanjiHyphenator(ku_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator latinHyphenator(la_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator lithuanianHyphenator(lt_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator mongolianHyphenator(mn_patterns, isCyrillicLetter, toLowerExtendedCyrillic);
LanguageHyphenator dutchHyphenator(nl_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator norwegianHyphenator(no_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator slovenianHyphenator(sl_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator albanianHyphenator(sq_patterns, isLatinLetter, toLowerLatin);
LanguageHyphenator serbianHyphenator(sr_patterns, isCyrillicLetter, toLowerExtendedCyrillic);
LanguageHyphenator turkishHyphenator(tr_patterns, isLatinLetter, toLowerTurkish);

using EntryArray = std::array<LanguageEntry, 29>;

// Section builds and previews may look a language up from different tasks.
std::mutex& loadMutex() {
  static std::mutex mutex;
  return mutex;
}

const EntryArray& entries() {
  static const EntryArray kEntries = {
      {{"english", "en", &englishHyphenator},       {"french", "fr", &frenchHyphenator},
       {"german", "de", &germanHyphenator},         {"russian", "ru", &russianHyphenator},
       {"spanish", "es", &spanishHyphenator},       {"italian", "it", &italianHyphenator},
       {"polish", "pl", &polishHyphenator},         {"portuguese", "pt", &portugueseHyphenator},
       {"swedish", "sv", &swedishHyphenator},       {"ukrainian", "uk", &ukrainianHyphenator},
       {"belarusian", "be", &belarusianHyphenator}, {"bulgarian", "bg", &bulgarianHyphenator},
       {"catalan", "ca", &catalanHyphenator},       {"czech", "cs", &czechHyphenator},
       {"danish", "da", &danishHyphenator},         {"finnish", "fi", &finnishHyphenator},
       {"galician", "gl", &galicianHyphenator},     {"croatian", "hr", &croatianHyphenator},
       {"icelandic", "is", &icelandicHyphenator},   {"kurmanji", "ku", &kurmanjiHyphenator},
       {"latin", "la", &latinHyphenator},           {"lithuanian", "lt", &lithuanianHyphenator},
       {"mongolian", "mn", &mongolianHyphenator},   {"dutch", "nl", &dutchHyphenator},
       {"norwegian", "no", &norwegianHyphenator},   {"slovenian", "sl", &slovenianHyphenator},
       {"albanian", "sq", &albanianHyphenator},     {"serbian", "sr", &serbianHyphenator},
       {"turkish", "tr", &turkishHyphenator}}};
  return kEntries;
}

}  // namespace

bool LanguageHyphenator::load() {
  if (patterns_.data) return true;
  // Plain CPU data read by the Liang walk; PSRAM only, since a missing trie
  // just means no hyphenation for this language.
  trie_ = inflatePackedAsset(
      {packed_.packed, static_cast<uint32_t>(packed_.packedSize), static_cast<uint32_t>(packed_.size)}, "HYPH");
  if (!trie_) return false;
  patterns_ = {packed_.rootOffset, trie_.get(), packed_.size};
  return true;
}

const LanguageHyphenator* getLanguageHyphenatorForPrimaryTag(const std::string& primaryTag) {
  const auto& allEntries = entries();
  const auto it = std::find_if(allEntries.begin(), allEntries.end(),
                               [&primaryTag](const LanguageEntry& entry) { return primaryTag == entry.primaryTag; });
  if (it == allEntries.end()) return nullptr;
  std::lock_guard<std::mutex> lock(loadMutex());
  if (!it->hyphenator->load()) {
    LOG_ERR("HYPH", "Hyphenation patterns for '%s' unavailable", it->primaryTag);
    return nullptr;
  }
  return it->hyphenator;
}

LanguageEntryView getLanguageEntries() {
  const auto& allEntries = entries();
  return LanguageEntryView{allEntries.data(), allEntries.size()};
}
