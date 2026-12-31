#pragma once

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Knobs.h>
#include <Logging.h>
#include <Memory.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "network/WifiPowerSaveGuard.h"

// WebSocketsServer whose shutdown cannot stall: close() writes a close frame
// to each client and retries for up to WEBSOCKETS_TCP_TIMEOUT (5 s) per client
// when a browser has stopped reading. Dropping the sockets first bounds the
// shutdown to the socket closes; browsers see an abnormal closure (1006).
class BoundedCloseWebSocketsServer : public WebSocketsServer {
 public:
  using WebSocketsServer::WebSocketsServer;
  void closeWithoutHandshake() {
#ifndef SIMULATOR
    for (auto& client : _clients) {
      if (client.tcp) clientDisconnect(&client);
    }
#endif
    close();
  }
};

// Structure to hold file information
struct FileInfo {
  String name;
  size_t size;
  uint32_t modified;  // packed FAT date << 16 | time (local), 0 for folders or unknown
  bool isEpub;
  bool isDirectory;
};

// Reports a waiting request, so the transfer power hold can start before
// WebServer::handleClient() blocks reading the request body.
class PendingAwareWebServer final : public WebServer {
 public:
  using WebServer::WebServer;
  bool requestPending();
  // WebServer keeps parsed request arguments (a JSON POST's whole "plain" body)
  // until the next request; plugin handlers drop them so outbound TLS can reuse
  // that memory at once.
  void releaseRequestArguments() {
#ifndef SIMULATOR
    delete[] _currentArgs;
    _currentArgs = nullptr;
    _currentArgCount = 0;
    delete[] _postArgs;
    _postArgs = nullptr;
    _postArgsLen = 0;
#endif
  }
  // Debug: WebServer's client state (HTTPClientStatus, HTTPMethod, ms in that state).
#ifndef SIMULATOR
  int clientStatus() const { return _currentStatus; }
  int clientMethod() const { return _currentMethod; }
  unsigned long clientStatusMs() const { return millis() - _statusChange; }
  // False when a malformed multipart body reaches an upload callback with no upload.
  bool hasUpload() const { return static_cast<bool>(_currentUpload); }
  // WebDAV PUT: hands the request body to the caller. _parseRequest's raw read
  // loop then ends at once, and the returned copy keeps the socket open after
  // handleClient() drops its own.
  NetworkClient takeRawBody() {
    _clientContentLength = 0;
    return _currentClient;
  }

 protected:
  size_t _currentClientWrite(const char* data, size_t size) override {
    return checkedWrite(size, WebServer::_currentClientWrite(data, size));
  }
  size_t _currentClientWrite_P(PGM_P data, size_t size) override {
    return checkedWrite(size, WebServer::_currentClientWrite_P(data, size));
  }

 private:
  size_t checkedWrite(size_t wanted, size_t sent) {
    // WebServer ignores short writes and would block again for every chunk. The handler keeps
    // sending the rest of its response to the closed client: one log line, not one per chunk.
    const bool wasShort = std::exchange(lastWriteShort, sent < wanted);
    if (lastWriteShort && !wasShort) {
      LOG_ERR("WEB", "Short response write: %u/%u, closing client", static_cast<unsigned>(sent),
              static_cast<unsigned>(wanted));
      _currentClient.stop();
    }
    return sent;
  }
  bool lastWriteShort = false;
#else
  int clientStatus() const { return -1; }
  int clientMethod() const { return -1; }
  unsigned long clientStatusMs() const { return 0; }
#endif
};

class CrossPointWebServer {
 public:
  struct WsUploadStatus {
    bool inProgress = false;
    size_t received = 0;
    size_t total = 0;
    std::string filename;
    std::string lastCompleteName;
    size_t lastCompleteSize = 0;
    unsigned long lastCompleteAt = 0;
  };

  // Used by POST upload handler
  struct UploadState {
    HalFile file;
    String fileName;
    String path = "/";
    size_t size = 0;
    bool success = false;
    String error = "";
    int errorStatus = 400;
    // Uploads land in <file>.part, renamed on success.
    String partPath;
    bool resumable = false;  // ?offset=N: a dropped part is kept for a retry

    // Upload write buffer - batches small writes into larger SD card operations
    // 4KB is a good balance: large enough to reduce syscall overhead, small enough
    // to keep individual write times short and the server responsive
    static constexpr size_t UPLOAD_BUFFER_SIZE = 4096;  // 4KB buffer
    HeapByteBuffer buffer;                              // allocated by the first upload, then reused
    size_t bufferPos = 0;

    // Keeps the WiFi modem awake for the duration of the upload; STA-mode power
    // save otherwise adds beacon-interval latency to every small write round trip
    std::unique_ptr<WifiPowerSaveGuard> powerSaveGuard;
  } upload;

  CrossPointWebServer();
  ~CrossPointWebServer();

  // Start the web server (call after WiFi is connected). Requests are served
  // on a dedicated task on the worker core; the server objects belong to that
  // task until stop() returns. `logOnly` serves just /api/psram-log (Goodies >
  // Wi-Fi remote): no file, settings, status, WebSocket or discovery handlers,
  // so nothing touches the SD card or I2C behind other screens.
  void begin(bool logOnly = false);

  // A running log-only STA server takes on every route (files, settings,
  // WebSocket, discovery) without closing its socket: File Transfer and
  // Calibre adopt the Goodies remote's server. False, still log-only or
  // stopped, when it can't (not log-only, AP mode, task start failed).
  bool upgradeToFull();

  // Stop the web server. Waits for the serving task to finish its current
  // request (an in-flight WebDAV PUT is aborted), so never call it from a
  // request handler. See waitForServeTask() for the time limits.
  void stop();

  // Check if server is running
  bool isRunning() const { return running.load(std::memory_order_acquire); }

  // True from the first byte of a request, upload or WebSocket message until
  // TRANSFER_LINGER_MS after the last one: CPU at full clock, no light sleep,
  // Wi-Fi modem awake. The linger keeps page loads and bursts fast. Log tail
  // and status polls end the hold they took without lingering.
  bool isTransferActive() const { return transferActive.load(std::memory_order_relaxed); }
  // True while a request has been served for over 100 ms or within `tailMs`
  // of the last request, upload chunk or WebSocket message. Log tail and
  // status polls never count. Unlike isTransferActive() it has no power
  // linger, so UI feedback can stop soon after data stops.
  bool isMovingData(unsigned long tailMs) const {
    const unsigned long startMs = requestStartMs.load(std::memory_order_relaxed);
    return (startMs != 0 && millis() - startMs >= 100) ||
           millis() - lastTransferMs.load(std::memory_order_relaxed) < tailMs;
  }
  // STA mode only. Between transfers the modem sleeps between DTIM beacons
  // and the device light-sleeps between polls; an AP must stay awake.
  bool allowsIdleSleep() const { return isRunning() && !apMode; }

  WsUploadStatus getWsUploadStatus() const;

  // True once after a client called POST /api/exit (the reply has been sent).
  bool consumeExitRequest() { return exitRequestPending.exchange(false, std::memory_order_acq_rel); }

  // Firmware .bin the exit request asked to flash (empty when none); cleared on read.
  std::string takeExitFlashPath();

 private:
  void registerFullRoutes();
  void startWsAndUdp();
  bool startServeTask(bool psramStack);
  std::unique_ptr<PendingAwareWebServer> server = nullptr;
  std::unique_ptr<BoundedCloseWebSocketsServer> wsServer = nullptr;
  std::atomic<bool> running{false};
  std::atomic<bool> exitRequestPending{false};  // set by POST /api/exit, consumed by the activity
  std::string exitFlashPath;                    // optional `flash` argument of POST /api/exit; stateMutex
  bool apMode = false;                          // true when running in AP mode, false for STA mode
  bool logOnly_ = false;                        // begin(true): just the remote's routes
  uint16_t port = 80;
  uint16_t wsPort = 81;  // WebSocket port
  int discoverySocket = -1;
  void openDiscoverySocket();
  void closeDiscoverySocket();
  void answerDiscovery() const;

  static KNOB_ALIAS(TRANSFER_LINGER_MS, transferLingerMs);  // Goodies > Knobs
  std::atomic<bool> transferActive{false};
  std::atomic<unsigned long> lastTransferMs{0};
  std::atomic<unsigned long> requestStartMs{0};  // handleClient() is serving a request since; 0 = none
  bool pollRequest = false;                      // serving task: the request is a poll
  void noteTransferActivity();
  void updateTransferIdle();
  void endTransferHold();
  void releasePollHold();
  // Idle STA modem sleep: MAX_MODEM for the log-only remote (Settings > Max
  // Wi-Fi powersave, listen interval 3), else MIN_MODEM. Also MIN_MODEM within
  // MDNS_AWAKE_MS of an mDNS frame, so crossdink.local queries get answered.
  void setIdleModemSleep();
  static KNOB_ALIAS(MDNS_AWAKE_MS, mdnsAwakeMs);  // Goodies > Knobs
  bool mdnsAwake_ = false;                        // serving task: MIN_MODEM for recent mDNS traffic
  void watchMdns(bool on);
  void updateMdnsAwake();
  // Idle STA: blocks until one of this server's sockets is readable or
  // IDLE_POLL_MS passes (to notice stop requests). False on a timeout.
  bool waitForTraffic();
  // Serving task, logged once a minute while idle-capable ([WEB] idle 60s).
  struct IdleStats {
    uint32_t traffic, spurious, timeouts, holds, logWaits, logWoken;
  };
  mutable IdleStats idleStats{};
  unsigned long idleStatsMs = 0;
  void logIdleStats();

  // Serving task. It owns server and wsServer between begin() and stop().
  // Same stack as Arduino's loopTask, which used to run these handlers.
  static constexpr uint32_t SERVER_TASK_STACK_BYTES = 8192;
  // Idle STA: the select() timeout that notices stop requests (traffic wakes
  // the task at once), and the poll when no socket can be watched.
  static KNOB_ALIAS(IDLE_POLL_MS, serverIdlePollMs);  // Goodies > Knobs, as the next
  static KNOB_ALIAS(ACTIVE_PASSES_PER_TICK, serverActivePasses);
  TaskHandle_t serverTask = nullptr;
  // Log-only server (Goodies remote): stack in PSRAM. None of its handlers
  // touch the SD card, and /api/ota's flash writes run on firmware_flash's
  // internal-stack worker. Such a task parks at exit; stop() deletes it.
  bool serverTaskPsram = false;
  SemaphoreHandle_t serverStopped = nullptr;
  std::atomic<bool> stopRequested{false};
  // Serving task: what it is in ("http", "ws", "udp", "select", "tick"), for stop()'s log.
  std::atomic<const char*> servePhase{"start"};
  // stop(): STOP_GRACE_MS for the current request, then this server's
  // connections are shut down (unblocks a stalled upload or a dead peer).
  // Past STOP_GIVE_UP_MS the device restarts instead of hanging the screen.
  static constexpr uint32_t STOP_GRACE_MS = 500;
  static constexpr uint32_t STOP_GIVE_UP_MS = 15000;
  // Waits for the serving task to exit and deletes it; false when it is stuck.
  bool waitForServeTask();
  void logStopWait(unsigned long waitedMs) const;
  // fn(fd, localPort) for each open socket on this server's ports.
  template <typename Fn>
  void forEachSocket(Fn fn) const;
  static void serverTaskMain(void* param);
  void serveUntilStopped();
  bool handleClient();  // true when it served a request

  // Guards exitFlashPath and wsStatus, which the activity reads.
  SemaphoreHandle_t stateMutex = nullptr;
  WsUploadStatus wsStatus;
  void publishWsStatus();

  // WebSocket upload state
  void onWebSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length);
  static void wsEventCallback(uint8_t num, WStype_t type, uint8_t* payload, size_t length);
  void abortWsUpload(const char* tag) const;
  // True once stop() began (running false): drops the client mid-upload.
  bool dropUploadIfStopping() const;

  // File scanning
  using FileVisitor = void (*)(const FileInfo& info, void* context);
  bool scanFiles(const char* path, FileVisitor visitor, void* context) const;
  String formatFileSize(size_t bytes) const;
  bool isEpubFile(const String& filename) const;

  // Request handlers
  void handleRoot() const;
  void handleJszip() const;
  void handleStyleCss() const;
  void handleLogo() const;
  void handleNotFound() const;
  void handleStatus() const;
  void handleLiteStatus() const;  // log-only server: no I2C or SD reads
#if CROSSDINK_PSRAM_LOG
  void handlePsramLog() const;
  void handlePsramLogStream();
  // GET /api/psram-log/stream clients. The serving task owns them: it pushes
  // new log text to each without blocking (pumpLogStreams) after every pass,
  // so idle text goes out on the next select timeout (serverIdlePollMs) and no
  // extra wakes are added. stop() closes them; a slow reader gets a gap line.
  struct LogStream {
    NetworkClient client;  // fd() < 0: free slot
    uint32_t cursor = 0;   // next PsramLog offset to send
  };
  static constexpr int LOG_STREAMS = 2;  // xink-dt plus psram-log-watcher
  LogStream logStreams[LOG_STREAMS];
  int logStreamsOpen = 0;
  int logStreamNext = 0;  // slot a third client replaces
  void pumpLogStreams();
  void closeLogStream(LogStream& stream, const char* why);
  void handleRemoteCmd() const;
  void handleScreenshot() const;
  void handleApiDownload() const;
  void handleApiDelete() const;
  void handleApiFiles() const;
  void handleApiUpload();
  void handleApiUploadPost();
  void handleOtaData() const;
  void handleOtaDone() const;
  void handleImageData() const;
  void handleImageDone() const;
#endif
  void handleExit();
  void handleFileList() const;
  void handleFileListData() const;
  void handleDownload() const;
  void handleUpload(UploadState& state) const;
  void abortUpload(UploadState& state) const;
  void handleUploadPost(UploadState& state) const;
  void handleCreateFolder() const;
  void handleRename() const;
  void handleMove() const;
  void handleDelete() const;

  // Settings handlers
  void handleSettingsPage() const;
  void handleGetSettings() const;
  void handlePostSettings();
  void handleGetStatusBars() const;
  void handlePostStatusBars();

  // Theme pack handlers
  void handleThemesPage() const;
  void sendThemeState() const;
  void handleThemePick();

  // Font management handlers
  void handleFontsPage() const;
  void handleLogsPage() const;
  void handleFontList() const;
  void handleFontUpload();
  void handleFontUploadData();
  void abortFontUpload();
  void handleFontDelete();

  // Font upload state
  struct FontUploadState {
    HalFile file;
    std::string familyName;
    std::string filePath;
    bool valid = false;
    size_t bytesWritten = 0;
    static constexpr size_t BUFFER_SIZE = 4096;
    HeapByteBuffer buffer;  // allocated by the first upload, then reused
    size_t bufferPos = 0;
    bool outOfMemory = false;
  } fontUpload;

  // OPDS server handlers
  void handleGetOpdsServers() const;
  void handlePostOpdsServer();
  void handleDeleteOpdsServer();

  // Wi-Fi credential handlers
  void handleGetWifiNetworks() const;
  void handlePostWifiNetwork();
  void handleDeleteWifiNetwork();
  // Missing or malformed JSON sends a 400 response and returns false.
  bool readJsonBody(JsonDocument& out) const;
  void sendJson(const JsonDocument& doc) const;
  bool rejectIfPluginsDisabled() const;
  void handlePluginList() const;  // GET  /api/plugins   -> discovered plugins
  void handlePluginFile() const;  // GET  /plugin?name&file -> serve SD file
  void handleRelay();             // POST /api/relay     -> device makes an HTTP(S) call
  void handleCrypto();            // POST /api/crypto    -> generic crypto primitive (base64 I/O)
  void handleFetch();             // POST /api/fetch     -> device downloads a URL to SD
  void handleBookKey();           // POST /api/book-key  -> store a protected book's wrapped content key
  void handlePluginFs();          // POST /api/plugin-fs -> plugin writes a small file to SD
  void handlePluginFsUpload();    // its multipart file part, streamed to <path>.tmp

  // One /api/plugin-fs write in flight: chunks land in `tmp`, which replaces
  // `path` only after a complete, non-empty body.
  struct PluginFsUploadState {
    HalFile file;
    std::string path, tmp;
    size_t bytes = 0;
    bool started = false;
    int errorStatus = 0;  // non-zero: HTTP status to answer with
    const char* error = nullptr;
  } pluginFsUpload;

  // SD-plugin job queue. External systems (a companion app, a script) enqueue
  // {plugin, action, args}; any open page hosting the plugin (File Manager,
  // Settings, or the headless /plugins-run page) claims and executes it, then
  // posts the result. The firmware only stores small JSON blobs — plugin logic
  // never runs on-device. Fixed pool inside this (heap-allocated, web-session
  // lifetime) object: no allocation per job, oldest finished slot recycled.
  struct PluginJob {
    uint32_t id = 0;         // 0 = empty slot
    uint32_t claim = 0;      // current claim; a completion must echo it
    uint32_t updatedAt = 0;  // millis() of last state change
    uint8_t state = 0;
    char plugin[24] = {0};
    char action[24] = {0};
    char args[192] = {0};    // Serialized JSON value
    char result[192] = {0};  // Serialized JSON value from the executor
  };
  static constexpr uint8_t JOB_EMPTY = 0;
  static constexpr uint8_t JOB_PENDING = 1;
  static constexpr uint8_t JOB_RUNNING = 2;
  static constexpr uint8_t JOB_DONE = 3;
  static constexpr uint8_t JOB_ERROR = 4;
  static constexpr size_t MAX_PLUGIN_JOBS = 6;
  static constexpr uint32_t PLUGIN_JOB_LEASE_MS = 10UL * 60 * 1000;
  PluginJob pluginJobs[MAX_PLUGIN_JOBS];
  uint32_t nextPluginJobId = 1;
  uint32_t nextPluginJobClaim = 1;
  PluginJob* allocPluginJob();
  void handlePluginRunnerPage() const;  // GET /plugins-run -> headless executor page
  void handlePluginJobSubmit();         // POST /api/plugin-jobs          -> {id}
  void handlePluginJobClaim();          // GET  /api/plugin-jobs/claim    -> next pending job for a plugin
  void handlePluginJobComplete();       // POST /api/plugin-jobs/complete -> executor posts the outcome
  void handlePluginJobStatus();         // GET  /api/plugin-jobs/status   -> external caller polls

  // An outbound transfer blocks the serving task for its whole duration, so
  // the WebSocket server and discovery UDP cannot answer anyone until it
  // finishes; their buffers are worth more as TLS headroom (4.4KB heap floor
  // measured with them resident during a large transfer).
  void suspendTransferServices();
  void resumeTransferServices();
  void releasePluginRequest();
  void streamFileToClient(HalFile& file) const;
};
