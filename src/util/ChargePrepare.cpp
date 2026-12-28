#include "ChargePrepare.h"

#include <Epub.h>
#include <Epub/Section.h>
#include <Epub/SpinePageIndex.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <InflateReader.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_task_wdt.h>

#include <memory>
#include <string>
#include <vector>

#include "BookFinished.h"
#include "BookSettings.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "ReadingStatsStore.h"
#include "RecentBooksStore.h"
#include "SdCardFontGlobals.h"
#include "activities/reader/EpubReaderUtils.h"
#include "activities/reader/ReaderMargins.h"
#include "activities/reader/ReaderUtils.h"

namespace {

// Short enough that a power press is answered promptly between two slices.
constexpr uint32_t SLICE_MS = 100;
// A chapter keeps its inflated text beside its layout, so a long book can take
// tens of MB. Below this much free space nothing is prepared.
constexpr uint64_t MIN_FREE_BYTES = 128ULL * 1024 * 1024;
// A chapter that cannot be laid out fails again next time; a book with this
// many is left to the reader, which reports the failure.
constexpr int MAX_FAILED_CHAPTERS = 3;
// Consecutive "no power" samples (one a second) before the cable counts as out:
// the X3 reads its gauge over I2C, where one read can fail.
constexpr uint8_t UNPLUGGED_SAMPLES = 3;
constexpr unsigned long POWER_SAMPLE_MS = 1000;
// Counts the runs that started on a book and never left it, i.e. crashed.
constexpr const char* ATTEMPT_FILE = "/prepare.bin";
constexpr uint8_t MAX_ATTEMPTS = 2;

class Job {
 public:
  explicit Job(GfxRenderer& renderer) : renderer(renderer) {}

  ChargePrepare::Result run() {
    prepareBook(APP_STATE.openEpubPath);
    const auto& recents = RECENT_BOOKS.getBooks();
    for (size_t i = 0; i < recents.size() && !stopped(); i++) {
      if (recents[i].path != APP_STATE.openEpubPath) prepareBook(recents[i].path);
    }
    return result;
  }

 private:
  GfxRenderer& renderer;
  ChargePrepare::Result result = ChargePrepare::Result::Done;
  bool halted = false;      // no room on the card or in the heap: stop, then sleep
  bool powerArmed = false;  // the press that asked for sleep has been released
  bool spaceChecked = false;
  uint8_t missedPower = 0;
  unsigned long lastPowerSampleMs = 0;

  bool stopped() const { return halted || result != ChargePrepare::Result::Done; }

  // Watchdog, power button and cable, between two units of work. False = stop.
  bool poll() {
    esp_task_wdt_reset();
    delay(1);
    gpio.update();
#ifdef SIMULATOR
    const bool pressed = gpio.isPressed(HalGPIO::BTN_POWER);
#else
    // The raw pin as well: between slices there are too few update()s for the
    // debounced level to follow a short press.
    const bool pressed = gpio.isHeldNow(HalGPIO::BTN_POWER, 2) || gpio.isPressed(HalGPIO::BTN_POWER);
#endif
    if (!pressed) {
      powerArmed = true;
    } else if (powerArmed) {
      result = ChargePrepare::Result::PowerPressed;
      return false;
    }
    const unsigned long now = millis();
    if (now - lastPowerSampleMs >= POWER_SAMPLE_MS) {
      lastPowerSampleMs = now;
      missedPower = gpio.isUsbConnectedCached() ? 0 : missedPower + 1;
      if (missedPower >= UNPLUGGED_SAMPLES) result = ChargePrepare::Result::Unplugged;
    }
    return !stopped();
  }

  // Asked once, before the first chapter is built: the SDK walks the whole FAT.
  bool cardHasRoom() {
    if (spaceChecked) return true;
    spaceChecked = true;
#ifdef SIMULATOR
    return true;  // the simulator's card is a folder on the host
#else
    const uint64_t total = Storage.sdTotalBytes();
    const uint64_t used = Storage.sdUsedBytes();
    if (total > used && total - used >= MIN_FREE_BYTES) return true;
#endif
    LOG_INF("CHG", "Not enough free space on the card, nothing prepared");
    halted = true;
    return false;
  }

  bool heapHasRoom() {
    if (auto* fcm = renderer.getFontCacheManager()) fcm->clearCache();
    if (ReaderUtils::sectionBuildFitsNow()) return true;
    LOG_ERR("CHG", "Not enough memory: largest block %u", static_cast<unsigned>(ReaderUtils::largestFreeBlock()));
    halted = true;
    return false;
  }

  void prepareBook(const std::string& path) {
    if (stopped() || !FsHelpers::hasEpubExtension(path) || !Storage.exists(path.c_str()) ||
        BookFinished::isFinished(path)) {
      return;
    }
    if (!poll()) return;

    // The book's own settings and font, exactly as opening it applies them: they
    // are part of the cache key.
    const std::string cacheDir = Epub::resolveCachePath(path, "/.crosspoint");
    BookSettings::end();
    BookSettings::begin(cacheDir);
    ensureSdFontLoaded();
    ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);

    Storage.mkdir(cacheDir.c_str());
    const std::string attemptPath = cacheDir + ATTEMPT_FILE;
    const uint8_t attempts = readAttempts(attemptPath);
    if (attempts >= MAX_ATTEMPTS) {
      LOG_ERR("CHG", "Skipping %s: it stopped the last %u runs", path.c_str(), attempts);
    } else {
      prepareChapters(path, attemptPath, attempts);
      Storage.remove(attemptPath.c_str());
    }
    BookSettings::end();
  }

  static uint8_t readAttempts(const std::string& path) {
    if (!Storage.exists(path.c_str())) return 0;
    FsFile file;
    uint8_t attempts = 0;
    if (!Storage.openFileForRead("CHG", path, file)) return 0;
    if (file.read(&attempts, 1) != 1) attempts = 0;
    file.close();
    return attempts;
  }

  static void writeAttempts(const std::string& path, const uint8_t attempts) {
    FsFile file;
    if (!Storage.openFileForWrite("CHG", path, file)) return;
    file.write(&attempts, 1);
    file.close();
  }

  void prepareChapters(const std::string& path, const std::string& attemptPath, const uint8_t attempts) {
    const bool cached = Epub::hasCache(path, "/.crosspoint", SETTINGS.embeddedStyle == 0);
    if (!cached && (!cardHasRoom() || !heapHasRoom())) return;
    writeAttempts(attemptPath, attempts + 1);

    // Heap: one Epub (its spine and TOC stay on the card), as large as the open
    // book's and freed before the next one. Section shares ownership of it.
    auto loaded = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
    if (!loaded) {
      LOG_ERR("CHG", "Out of memory opening %s", path.c_str());
      halted = true;
      return;
    }
    const std::shared_ptr<Epub> epub = std::move(loaded);
    {
      InflateScratchLease scratch(renderer.getFrameBuffer(), renderer.getBufferSize());
      if (!epub->load(true, SETTINGS.embeddedStyle == 0)) {
        LOG_ERR("CHG", "Could not open %s", path.c_str());
        return;
      }
    }
    epub->setupCacheDir();

    const ReaderMargins margins = computeReaderMargins(renderer, /*autoPageTurn=*/false);
    const auto width = static_cast<uint16_t>(renderer.getScreenWidth() - margins.left - margins.right);
    const auto height = static_cast<uint16_t>(renderer.getScreenHeight() - margins.top - margins.bottom);
    const uint32_t layoutKey = Section::layoutKey(SETTINGS.getReaderFontId(), SETTINGS.getReaderLineCompression(),
                                                  SETTINGS.extraParagraphSpacing, SETTINGS.paragraphAlignment, width,
                                                  height, SETTINGS.hyphenationEnabled, SETTINGS.embeddedStyle,
                                                  SETTINGS.imageRendering, ReaderUtils::effectiveFootnoteDisplay(),
                                                  SETTINGS.bionicReading, SETTINGS.readerTextLayout());

    // From the chapter being read to the end, then the ones before it: if the
    // cable comes out early, what is ready is what comes next.
    const int spineCount = epub->getSpineItemsCount();
    if (spineCount <= 0) return;
    EpubReaderUtils::Progress progress;
    int first = 0;
    if (EpubReaderUtils::loadProgress(*epub, progress, "CHG") && progress.spineIndex >= 0 &&
        progress.spineIndex < spineCount) {
      first = progress.spineIndex;
    }

    // Page counts for the reader's "pages left in book", collected here and
    // written once: SpinePageIndex::record() would rewrite the table per chapter.
    std::vector<uint16_t> counts;
    const bool hadTable =
        SpinePageIndex::read(epub->getCachePath(), layoutKey, static_cast<uint16_t>(spineCount), counts);
    if (!hadTable) counts.assign(spineCount, 0);

    int built = 0;
    int failed = 0;
    bool countsChanged = false;
    const unsigned long startMs = millis();
    for (int i = 0; i < spineCount && failed < MAX_FAILED_CHAPTERS && poll(); i++) {
      const int spineIndex = (first + i) % spineCount;
      Section section(epub, spineIndex, renderer);
      if (!section.loadSectionFile(SETTINGS.getReaderFontId(), SETTINGS.getReaderLineCompression(),
                                   SETTINGS.extraParagraphSpacing, SETTINGS.paragraphAlignment, width, height,
                                   SETTINGS.hyphenationEnabled, SETTINGS.embeddedStyle, SETTINGS.imageRendering,
                                   ReaderUtils::effectiveFootnoteDisplay(), SETTINGS.bionicReading,
                                   SETTINGS.readerTextLayout())) {
        if (!cardHasRoom() || !heapHasRoom()) break;
        if (!buildChapter(section, width, height)) {
          if (stopped()) break;
          LOG_ERR("CHG", "Chapter %d could not be laid out", spineIndex);
          failed++;
          continue;
        }
        built++;
      }
      if (counts[spineIndex] != section.pageCount) {
        counts[spineIndex] = section.pageCount;
        countsChanged = true;
      }
    }
    if (countsChanged) SpinePageIndex::writeAll(epub->getCachePath(), layoutKey, counts);
    LOG_INF("CHG", "%s: %d chapters prepared, %d failed, %lu ms, stack left %u", path.c_str(), built, failed,
            millis() - startMs, static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  }

  bool buildChapter(Section& section, const uint16_t width, const uint16_t height) {
    if (!section.startSectionBuild(
            SETTINGS.getReaderFontId(), SETTINGS.getCodeFontId(), SETTINGS.getReaderLineCompression(),
            SETTINGS.extraParagraphSpacing, SETTINGS.paragraphAlignment, width, height, SETTINGS.hyphenationEnabled,
            SETTINGS.embeddedStyle, SETTINGS.imageRendering, ReaderUtils::effectiveFootnoteDisplay(),
            SETTINGS.bionicReading, SETTINGS.readerTextLayout())) {
      return false;
    }
    while (true) {
      if (auto* fcm = renderer.getFontCacheManager()) fcm->clearCache();
      switch (section.stepSectionBuild(SLICE_MS)) {
        case Section::BuildStep::Done:
          return true;
        case Section::BuildStep::Failed:
          return false;
        case Section::BuildStep::More:
          break;
      }
      if (!poll()) {
        section.abortSectionBuild();
        return false;
      }
    }
  }
};

}  // namespace

bool ChargePrepare::shouldRun() { return SETTINGS.prepareWhileCharging && gpio.isUsbConnectedCached(); }

ChargePrepare::Result ChargePrepare::run(GfxRenderer& renderer) {
  HalPowerManager::Lock powerLock;
  LOG_INF("CHG", "Preparing books while charging");
  const auto orientation = renderer.getOrientation();
  READING_STATS.ensureLoaded();  // which books are finished
  const Result result = Job(renderer).run();
  renderer.setOrientation(orientation);
  LOG_INF("CHG", "Preparing ended: %s",
          result == Result::Done ? "done" : (result == Result::Unplugged ? "unplugged" : "power pressed"));
  return result;
}
