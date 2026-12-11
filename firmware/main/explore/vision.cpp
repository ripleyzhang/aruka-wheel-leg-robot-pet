#include "vision.h"
#include "sdkconfig.h"

#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

#include "nvs.h"
#include "nvs_flash.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "usb/uvc_host.h"

#include "mjpeg_tables.h"

#include "system/diagnostics.h"
#ifdef ARUKA_VISION_PAN_SEARCH
#include "driver/gpio.h"
#include "driver/ledc.h"
#endif
#if CONFIG_ARUKA_VISION_BENCH
#include "dl_detect_yolo11_postprocessor.hpp"
#include "coco_labels.h"

#if !CONFIG_COCO_DETECT_MODEL_IN_FLASH_RODATA || !CONFIG_FLASH_COCO_DETECT_YOLO11N_320_S8_V1
#error "H8 requires the embedded 320-pixel COCO detector"
#endif

extern const uint8_t coco_detect_espdl[] asm("_binary_coco_detect_espdl_start");
#endif

namespace {
constexpr char TAG[] = "ARUKA_VISION";
constexpr unsigned Width = ARUKA_VISION_WIDTH;
constexpr unsigned Height = ARUKA_VISION_HEIGHT;
#ifdef ARUKA_VISION_BOTTLE_BENCH
constexpr size_t JpegCapacity = 160 * 1024;
#else
constexpr size_t JpegCapacity = 64 * 1024;
#endif
int64_t activation_us;
#if CONFIG_ARUKA_CAMERA_BENCH
constexpr int64_t DisplayCaptureMaxAgeUs = 3000000;
constexpr int64_t SoakIntervalUs = 60000000;
std::atomic<unsigned> capture_count{0}, rejected_count{0};
unsigned received_sequence;
std::atomic<const char *> camera_state{"OFF"};
#else
#ifdef ARUKA_U2_STATIC_IMAGE
constexpr int64_t ReportMaxAgeUs = 30000000;
#else
constexpr int64_t ReportMaxAgeUs = 12000000;
#endif
#endif
enum FrameSlot { Idle, Requested, Writing, Ready };
enum HostState { Starting, Online, Finished, Failed };
enum Checkpoint {
  UsbStart, StreamOpen, FrameWait, JpegDecode, ModelLoad, Inference, Cleanup,
  StreamClose, UvcUninstall, UsbUninstall, BufferRelease, ModelRelease, StreamStart,
};
constexpr uint32_t CheckpointTag = 0x48380000;
RTC_NOINIT_ATTR volatile uint32_t retained_checkpoint;

void checkpoint(Checkpoint stage) {
  retained_checkpoint = CheckpointTag | static_cast<uint32_t>(stage);
}

struct Camera {
  uint8_t address;
  uint8_t stream;
  size_t modes;
};

std::atomic<bool> running{false}, stop_requested{false}, host_stop{false}, disconnected{false};
std::atomic<int> host_state{Finished}, frame_slot{Idle};
#if defined(ARUKA_VISION_TIMING_LCD) && !defined(ARUKA_U2_STATIC_IMAGE)
std::atomic<unsigned> uvc_frames{0}, uvc_rejected{0}, uvc_errors{0}, uvc_overflows{0}, uvc_underflows{0};
#endif
QueueHandle_t camera_queue;
uint8_t *jpeg;
size_t jpeg_size;
int64_t received_us;
portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
char status_text[80] = "Waiting for camera";
int64_t status_received_us;
const uint16_t *preview_frame;
bool preview_borrowed;
#if CONFIG_ARUKA_VISION_BENCH
aruka_detection_t latest_detection{};
bool detection_fault;
#endif

void publish(const char *text, int64_t capture = 0, const uint16_t *pixels = nullptr,
             const aruka_detection_t *detection = nullptr, bool fault = false) {
  portENTER_CRITICAL(&status_lock);
  strlcpy(status_text, text, sizeof(status_text));
  status_received_us = capture;
  preview_frame = pixels;
#if CONFIG_ARUKA_VISION_BENCH
  latest_detection = detection ? *detection : aruka_detection_t{};
  detection_fault = fault;
#endif
  portEXIT_CRITICAL(&status_lock);
#if CONFIG_ARUKA_VISION_BENCH
  if (fault) aruka_diag_event("WARN", "sensor", "detector_failure", "U2 detector pipeline unavailable");
#endif
}

bool preview_busy() {
  portENTER_CRITICAL(&status_lock);
  const bool busy = preview_frame || preview_borrowed;
  portEXIT_CRITICAL(&status_lock);
  return busy;
}

#ifdef ARUKA_VISION_PAN_SEARCH
constexpr unsigned CalibratedPanPositions[] = {ARUKA_PAN_POSITIONS_US};
constexpr unsigned PanPositionCount = sizeof(CalibratedPanPositions) / sizeof(CalibratedPanPositions[0]);
static_assert(PanPositionCount == 3 || PanPositionCount == 5 || PanPositionCount == 6);
constexpr ledc_channel_t PanChannel = LEDC_CHANNEL_0;
static_assert(CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH != PanChannel);

esp_err_t move_pan(unsigned position) {
  if (position == 0) {
    ledc_timer_config_t timer{};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_14_BIT;
    timer.timer_num = LEDC_TIMER_0;
    timer.freq_hz = 50;
    timer.clk_cfg = LEDC_AUTO_CLK;
    esp_err_t err = ledc_timer_config(&timer);
    if (err != ESP_OK) return err;

    ledc_channel_config_t channel{};
    channel.gpio_num = GPIO_NUM_21;
    channel.speed_mode = LEDC_LOW_SPEED_MODE;
    channel.channel = PanChannel;
    channel.timer_sel = LEDC_TIMER_0;
    err = ledc_channel_config(&channel);
    if (err != ESP_OK) return err;
  }
  if (stop_requested || disconnected) return ledc_stop(LEDC_LOW_SPEED_MODE, PanChannel, 0);

  // Keep the five-point center-first sweep. Other sizes use the configured order.
  constexpr unsigned center_first[] = {2, 1, 0, 3, 4};
  const unsigned index = PanPositionCount == 5 ? center_first[position] : position;
  const unsigned pulse = CalibratedPanPositions[index];
  const unsigned duty = (pulse * (1u << LEDC_TIMER_14_BIT) + 10000) / 20000;
  esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, PanChannel, duty);
  if (err == ESP_OK) err = ledc_update_duty(LEDC_LOW_SPEED_MODE, PanChannel);
  if (err == ESP_OK) {
    const int64_t until = esp_timer_get_time() + 700000;
    while (!stop_requested && !disconnected && esp_timer_get_time() < until) {
      vTaskDelay(pdMS_TO_TICKS(20));
    }
  }
  const esp_err_t stopped = ledc_stop(LEDC_LOW_SPEED_MODE, PanChannel, 0);
  ESP_LOGI(TAG, "Pan %u/%u: %u us, output off: %s", position + 1, PanPositionCount,
           pulse, esp_err_to_name(stopped));
  return stopped != ESP_OK ? stopped : err;
}
#endif

void memory(const char *stage) {
  char message[192];
  snprintf(message, sizeof(message),
           "%s bytes: internal=%u largest=%u DMA=%u largest=%u PSRAM=%u largest=%u worker stack HWM=%u",
           stage, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
           (unsigned)uxTaskGetStackHighWaterMark(nullptr));
  ESP_LOGI(TAG, "%s", message);
#if CONFIG_ARUKA_CAMERA_BENCH
  aruka_diag_event("INFO", "sensor", "camera_memory", message);
#endif
}

[[maybe_unused]] void usb_task(void *) {
  usb_host_config_t config{};
  config.intr_flags = ESP_INTR_FLAG_LOWMED;
  esp_err_t err = usb_host_install(&config);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "USB host install: %s", esp_err_to_name(err));
    host_state = Failed;
    vTaskDelete(nullptr);
    return;
  }
  host_state = Online;
  bool freeing = false;
  while (true) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(pdMS_TO_TICKS(50), &flags);
    if (host_stop && !freeing) {
      err = usb_host_device_free_all();
      if (err == ESP_OK) {
        if (usb_host_uninstall() == ESP_OK) break;
      } else if (err == ESP_ERR_NOT_FINISHED) {
        freeing = true;
      }
    }
    if (freeing && (flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE)) {
      if (usb_host_uninstall() == ESP_OK) break;
      freeing = false;
    }
  }
  host_state = Finished;
  vTaskDelete(nullptr);
}

[[maybe_unused]] void device_event(const uvc_host_driver_event_data_t *event, void *) {
  if (event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) return;
  const auto &device = event->device_connected;
  if (device.uvc_stream_index != 0) return;
  Camera camera{device.dev_addr, device.uvc_stream_index, device.frame_info_num};
  xQueueOverwrite(camera_queue, &camera);
}

void stream_event(const uvc_host_stream_event_data_t *event, void *) {
  if (event->type == UVC_HOST_DEVICE_DISCONNECTED) disconnected = true;
#if defined(ARUKA_VISION_TIMING_LCD) && !defined(ARUKA_U2_STATIC_IMAGE)
  if (event->type == UVC_HOST_TRANSFER_ERROR) ++uvc_errors;
  if (event->type == UVC_HOST_FRAME_BUFFER_OVERFLOW) ++uvc_overflows;
  if (event->type == UVC_HOST_FRAME_BUFFER_UNDERFLOW) ++uvc_underflows;
#endif
}

bool is_capture_format(uvc_host_stream_format format, unsigned width, unsigned height) {
  return format == UVC_VS_FORMAT_MJPEG && width == Width && height == Height;
}

bool frame_event(const uvc_host_frame_t *frame, void *) {
  if (stop_requested || disconnected) return true;
#if defined(ARUKA_VISION_TIMING_LCD) && !defined(ARUKA_U2_STATIC_IMAGE)
  ++uvc_frames;
#endif
  const auto &format = frame->vs_format;
  if (!frame->data_len || frame->data_len > JpegCapacity ||
      !is_capture_format(format.format, format.h_res, format.v_res)) {
#if CONFIG_ARUKA_CAMERA_BENCH
    ++rejected_count;
#endif
#if defined(ARUKA_VISION_TIMING_LCD) && !defined(ARUKA_U2_STATIC_IMAGE)
    ++uvc_rejected;
#endif
    return true;
  }
#if CONFIG_ARUKA_CAMERA_BENCH
  const unsigned sequence = ++capture_count;
#endif
  int expected = Requested;
  if (!frame_slot.compare_exchange_strong(expected, Writing)) return true;
  received_us = esp_timer_get_time();
#if CONFIG_ARUKA_CAMERA_BENCH
  received_sequence = sequence;
#endif
  jpeg_size = frame->data_len;
  memcpy(jpeg, frame->data, jpeg_size);
  frame_slot = Ready;
  return true; // Driver always retains ownership of its frame.
}

esp_err_t open_camera(const Camera &camera, uvc_host_stream_hdl_t *stream) {
  if (!camera.modes || camera.modes > 128) return ESP_ERR_NOT_SUPPORTED;
  auto *formats = static_cast<uvc_host_frame_info_t *>(
      calloc(camera.modes, sizeof(uvc_host_frame_info_t)));
  if (!formats) return ESP_ERR_NO_MEM;
  size_t count = camera.modes;
  esp_err_t err = uvc_host_get_frame_list(camera.address, camera.stream,
      reinterpret_cast<uvc_host_frame_info_t (*)[]>(formats), &count);
  float fps = 0;
  bool found = false;
  if (err == ESP_OK) {
    for (size_t i = 0; i < count; ++i) {
      const auto &mode = formats[i];
      if (is_capture_format(mode.format, mode.h_res, mode.v_res)) {
        fps = mode.default_interval ? 10000000.0f / mode.default_interval : 0;
        found = true;
        break;
      }
    }
  }
  free(formats);
  if (err != ESP_OK) return err;
  if (!found) return ESP_ERR_NOT_SUPPORTED;
  uvc_host_stream_config_t config{};
  config.event_cb = stream_event;
  config.frame_cb = frame_event;
  config.usb.dev_addr = camera.address;
  config.usb.vid = UVC_HOST_ANY_VID;
  config.usb.pid = UVC_HOST_ANY_PID;
  config.usb.uvc_stream_index = camera.stream;
  config.vs_format = {Width, Height, fps, UVC_VS_FORMAT_MJPEG};
#ifdef ARUKA_VISION_BOTTLE_BENCH
  config.advanced.number_of_frame_buffers = 3;
#else
  config.advanced.number_of_frame_buffers = 2;
#endif
  config.advanced.frame_size = JpegCapacity;
  config.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  config.advanced.number_of_urbs = 3;
  config.advanced.urb_size = 4096;
  disconnected = false;
  err = uvc_host_stream_open(&config, pdMS_TO_TICKS(3000), stream);
  if (err == ESP_OK && !stop_requested) {
    checkpoint(StreamStart);
    err = uvc_host_stream_start(*stream);
  }
  if (err != ESP_OK || stop_requested) return err;
  uvc_host_stream_format_t actual{};
  err = uvc_host_stream_format_get(*stream, &actual);
  if (err != ESP_OK) return err;
  ESP_LOGI(TAG, "Negotiated format=%d %ux%u @ %.1f fps", actual.format,
           actual.h_res, actual.v_res, actual.fps);
  if (!is_capture_format(actual.format, actual.h_res, actual.v_res))
    return ESP_ERR_NOT_SUPPORTED;
#if CONFIG_ARUKA_CAMERA_BENCH
  char message[96];
  snprintf(message, sizeof(message), "U1 negotiated MJPEG %ux%u at %.1f fps",
           actual.h_res, actual.v_res, actual.fps);
  aruka_diag_event("INFO", "sensor", "camera_format", message);
#endif
  return ESP_OK;
}

bool decode(uint8_t *pixels) {
  // Reject incomplete UVC payloads before invoking the JPEG library.
  if (!prepare_mjpeg(jpeg, &jpeg_size, JpegCapacity)) return false;
  jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
  config.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
  jpeg_dec_handle_t decoder = nullptr;
  if (jpeg_dec_open(&config, &decoder) != JPEG_ERR_OK) return false;
  jpeg_dec_io_t io{};
  io.inbuf = jpeg;
  io.inbuf_len = static_cast<int>(jpeg_size);
  jpeg_dec_header_info_t info{};
  int output_size = 0;
  bool ok = jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK &&
            info.width == Width && info.height == Height &&
            jpeg_dec_get_outbuf_len(decoder, &output_size) == JPEG_ERR_OK &&
            output_size == static_cast<int>(Width * Height * 2);
  if (ok) {
    io.outbuf = pixels;
    ok = jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
  }
  jpeg_dec_close(decoder);
  return ok;
}

#if CONFIG_ARUKA_CAMERA_BENCH
struct CaptureStats {
  int64_t first_us = 0;
  int64_t last_us = 0;
  int64_t max_gap_us = 0;
  unsigned first_capture_count = 0;
  unsigned last_capture_count = 0;
  unsigned decoded = 0;
  unsigned decode_errors = 0;
  bool soak_reported = false;

  void process(uint8_t *pixels) {
    checkpoint(JpegDecode);
    if (!decode(pixels)) {
      ++decode_errors;
      camera_state = "FAULT";
      publish("JPEG decode error", 0, nullptr, nullptr, true);
      return;
    }
    if (stop_requested || disconnected) return;
    if (!decoded) {
      first_us = received_us;
      first_capture_count = received_sequence;
      char message[96];
      snprintf(message, sizeof(message), "U1 first decoded frame in %lld ms",
               (long long)((esp_timer_get_time() - activation_us) / 1000));
      aruka_diag_event("INFO", "sensor", "camera_startup", message);
    } else if (received_us - last_us > max_gap_us) {
      max_gap_us = received_us - last_us;
    }
    last_us = received_us;
    last_capture_count = received_sequence;
    ++decoded;
    camera_state = "ACTIVE";
    publish("", received_us, reinterpret_cast<const uint16_t *>(pixels));
    if (!soak_reported && last_us - first_us >= SoakIntervalUs) {
      report("60 s window");
      soak_reported = true;
    }
  }

  void report(const char *stage) const {
    const double seconds = (last_us - first_us) / 1000000.0;
    char message[192];
    snprintf(message, sizeof(message),
             "U1 %s: %.1f s, capture %.1f fps, decode %.1f fps, decoded=%u, rejected=%u, decode errors=%u, max frame gap=%lld ms",
             stage, seconds, seconds > 0 ? (last_capture_count - first_capture_count) / seconds : 0.0,
             seconds > 0 ? (decoded - 1) / seconds : 0.0, decoded, rejected_count.load(),
             decode_errors, (long long)(max_gap_us / 1000));
    ESP_LOGI(TAG, "%s", message);
    aruka_diag_event("INFO", "sensor", "camera_capture", message);
  }
};
#else
bool valid_tensor(const dl::TensorBase *tensor, int side, int channels) {
  return tensor && tensor->data && tensor->dtype == dl::DATA_TYPE_INT8 &&
         tensor->shape.size() == 4 && tensor->shape[0] == 1 &&
         tensor->shape[1] == side && tensor->shape[2] == side &&
         tensor->shape[3] == channels;
}

// Use the same ESP-DL YOLO11n model and processing as COCO Detect, but
// validate tensor allocation before constructing the pre/postprocessors.
struct Detector {
#if defined(ARUKA_VISION_PSRAM_PARAMS) || defined(ARUKA_VISION_BOTTLE_BENCH)
  static constexpr bool CopyParams = true;
#else
  static constexpr bool CopyParams = false;
#endif
  static constexpr const char *ParamMode = CopyParams ? "psram" : "flash";
#ifdef ARUKA_VISION_BOTTLE_BENCH
  static constexpr dl::runtime_mode_t Runtime = dl::RUNTIME_MODE_AUTO;
#else
  static constexpr dl::runtime_mode_t Runtime = dl::RUNTIME_MODE_SINGLE_CORE;
#endif
  std::unique_ptr<dl::Model> model;
  std::unique_ptr<dl::image::ImagePreprocessor> preprocessor;
  std::unique_ptr<dl::detect::yolo11PostProcessor> postprocessor;
  unsigned frame_number = 0;
  int64_t last_publish_us = 0;

  bool start() {
    checkpoint(ModelLoad);
    memory("before model load");
    const int64_t started = esp_timer_get_time();
    const size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    model.reset(new (std::nothrow) dl::Model(
        reinterpret_cast<const char *>(coco_detect_espdl),
        "coco_detect_yolo11n_320_s8_v1.espdl", fbs::MODEL_LOCATION_IN_FLASH_RODATA,
        0, dl::MEMORY_MANAGER_GREEDY, nullptr, CopyParams));
    if (!model) return false;

    if (!valid_tensor(model->get_input(), 320, 3)) return false;
    const char *const boxes[] = {"box0", "box1", "box2"};
    const char *const scores[] = {"score0", "score1", "score2"};
    for (unsigned i = 0; i < 3; ++i) {
      const auto *box = model->get_output(boxes[i]);
      const auto *score = model->get_output(scores[i]);
      const int side = 40 >> i;
      if (!valid_tensor(box, side, 64) || !valid_tensor(score, side, 80)) return false;
    }

    model->minimize();
    preprocessor.reset(new (std::nothrow)
        dl::image::ImagePreprocessor(model.get(), {0, 0, 0}, {255, 255, 255}));
    if (!preprocessor) return false;
    preprocessor->enable_letterbox({114, 114, 114});
    postprocessor.reset(new (std::nothrow) dl::detect::yolo11PostProcessor(
        model.get(), preprocessor.get(), 0.4f, 0.7f, 10,
        {{8, 8, 4, 4}, {16, 16, 8, 8}, {32, 32, 16, 16}}));
    if (!postprocessor) return false;
    const int64_t loaded = esp_timer_get_time();
    const size_t copied = model->get_memory_info()["parameter_copy"].psram;
    char message[160];
    snprintf(message, sizeof(message), "params=%s load=%lld ms param_copy=%zu B PSRAM free=%zu->%zu largest=%zu B",
             ParamMode, (long long)((loaded - started) / 1000), copied, psram_before,
             heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    ESP_LOGI(TAG, "%s", message);
    aruka_diag_event("INFO", "sensor", "detector_model_load", message);
    memory("after model load");
    return true;
  }
};

bool detect(Detector &detector, uint8_t *pixels, int64_t capture, int64_t jpeg_us,
            int64_t requested) {
  if (stop_requested || disconnected) return false;
  dl::image::img_t image{};
  image.data = pixels;
  image.width = Width;
  image.height = Height;
  image.pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565LE;
  const int64_t decoded = esp_timer_get_time();
  checkpoint(Inference);
  detector.preprocessor->preprocess(image);
  const int64_t inference_started = esp_timer_get_time();
  // ESP-DL stages share one execution context. Block between stages so
  // the core's idle task can run, and honor Stop between groups of operators.
  constexpr int stages = 32;
  for (int stage = 0; stage < stages; ++stage) {
    if (stop_requested || disconnected) return false;
    detector.model->run(stages, stage, Detector::Runtime);
    if (stage + 1 < stages) vTaskDelay(1);
  }
  if (stop_requested || disconnected) return false;
  const int64_t post_started = esp_timer_get_time();
  detector.postprocessor->clear_result();
  detector.postprocessor->postprocess();
  const auto &results = detector.postprocessor->get_result(Width, Height);
  const int64_t done = esp_timer_get_time();
  if (stop_requested || disconnected) return false;

  aruka_detection_t detection{};
  detection.captured_us = capture;
  detection.latency_ms = (done - decoded) / 1000;
  unsigned bottle_permille = 0;
  // ESP-DL already undoes model letterboxing. Keep boxes in source-frame pixels.
  for (const auto &result : results) {
    if (result.category <= 0 || result.category >= 80 || !std::isfinite(result.score) ||
        result.score < 0.4f || result.score > 1.0f || result.box.size() != 4) continue;
    const char *label = coco_labels[result.category];
    const bool bottle = strcmp(label, "bottle") == 0;
#ifdef ARUKA_VISION_BOTTLE_BENCH
    if (!bottle) continue;
#endif
    const int x1 = std::clamp(result.box[0], 0, static_cast<int>(Width) - 1);
    const int y1 = std::clamp(result.box[1], 0, static_cast<int>(Height) - 1);
    const int x2 = std::clamp(result.box[2], 0, static_cast<int>(Width) - 1);
    const int y2 = std::clamp(result.box[3], 0, static_cast<int>(Height) - 1);
    if (x2 <= x1 || y2 <= y1) continue;
    detection.boxes[detection.count++] = {label, result.score,
        static_cast<uint16_t>(x1), static_cast<uint16_t>(y1),
        static_cast<uint16_t>(x2), static_cast<uint16_t>(y2)};
    if (bottle) {
      bottle_permille = std::max(bottle_permille, static_cast<unsigned>(result.score * 1000 + 0.5f));
    }
    if (detection.count == ARUKA_DETECTION_LIMIT) break;
  }
  const unsigned frame_number = ++detector.frame_number;
  const auto ms = [](int64_t us) { return static_cast<unsigned>(us / 1000); };
  const unsigned infer_ms = ms(post_started - inference_started);
  detection.completed_us = esp_timer_get_time();
  const char *notice = "";
#ifdef ARUKA_VISION_TIMING_LCD
  char timing_notice[80];
#if defined(ARUKA_VISION_PAN_SEARCH)
  const char *target = bottle_permille ? "Found" : frame_number == PanPositionCount ? "Not found" : "No bottle";
  snprintf(timing_notice, sizeof(timing_notice), "%s %u/%u I:%u ms",
           target, frame_number, PanPositionCount, infer_ms);
#elif defined(ARUKA_VISION_BOTTLE_BENCH)
  const char *target = bottle_permille ? "Bottle" : "No bottle";
  snprintf(timing_notice, sizeof(timing_notice), "%s #%u I:%u G:%u ms", target,
           frame_number, infer_ms, detector.last_publish_us
               ? ms(detection.completed_us - detector.last_publish_us) : 0);
#else
  snprintf(timing_notice, sizeof(timing_notice), "%s #%u  I:%u G:%u ms", Detector::ParamMode,
           frame_number, infer_ms, detector.last_publish_us
               ? ms(detection.completed_us - detector.last_publish_us) : 0);
#endif
  notice = timing_notice;
#endif
  publish(notice, capture, reinterpret_cast<const uint16_t *>(pixels), &detection);
  const int64_t published = esp_timer_get_time();
  char message[192];
  snprintf(message, sizeof(message),
           "params=%s frame=%u wait=%u jpeg=%u pre=%u infer=%u post=%u total=%u gap=%u ms bottle_pm=%u boxes=%u",
           Detector::ParamMode, frame_number, requested ? ms(capture - requested) : 0, ms(jpeg_us),
           ms(inference_started - decoded), infer_ms, ms(detection.completed_us - post_started),
           ms(published - capture), detector.last_publish_us ? ms(published - detector.last_publish_us) : 0,
           bottle_permille, detection.count);
  detector.last_publish_us = published;
  ESP_LOGI(TAG, "%s", message);
  aruka_diag_event("INFO", "sensor", "detector_result", message);
#ifdef ARUKA_U2_STATIC_IMAGE
  for (unsigned i = 0; i < detection.count; ++i) {
    const auto &box = detection.boxes[i];
    ESP_LOGI(TAG, "Static result: %s %.3f box=(%u,%u,%u,%u)",
             box.label, (double)box.confidence, box.x1, box.y1, box.x2, box.y2);
  }
#endif
  return bottle_permille != 0;
}
#endif

void close_camera(uvc_host_stream_hdl_t stream) {
  if (!stream) return;
  while (true) {
    esp_err_t err = uvc_host_stream_close(stream);
    if (err == ESP_OK) return;
    ESP_LOGE(TAG, "UVC close pending: %s", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

[[maybe_unused]] void capture_loop(uint8_t *pixels) {
  while (!stop_requested) {
    Camera camera{};
    if (xQueueReceive(camera_queue, &camera, pdMS_TO_TICKS(100)) != pdTRUE) continue;
#if CONFIG_ARUKA_CAMERA_BENCH
    camera_state = "INITIALIZING";
    CaptureStats stats;
    capture_count = 0;
    rejected_count = 0;
#endif
    if (stop_requested) break;
#if defined(ARUKA_VISION_TIMING_LCD) && !defined(ARUKA_U2_STATIC_IMAGE)
    uvc_frames = uvc_rejected = uvc_errors = uvc_overflows = uvc_underflows = 0;
#endif
    uvc_host_stream_hdl_t stream = nullptr;
    checkpoint(StreamOpen);
    esp_err_t err = open_camera(camera, &stream);
#if CONFIG_ARUKA_VISION_BENCH
    Detector detector;
    bool model_ready = false;
    bool detector_failed = false;
#endif
    if (err == ESP_OK) {
      checkpoint(FrameWait);
      publish("Waiting for first camera frame");
#if CONFIG_ARUKA_VISION_BENCH
      bool first_frame = true;
      int64_t requested_us = 0;
#endif
#ifdef ARUKA_VISION_BOTTLE_BENCH
      bool retried_first_frame = false;
#endif
#ifdef ARUKA_VISION_PAN_SEARCH
      bool search_started = false;
      bool discard_after_move = false;
#endif
      memory("camera streaming");
      int64_t frame_wait_started = esp_timer_get_time();
      bool frame_warning = false;
      while (!stop_requested && !disconnected) {
        const int state = frame_slot.load();
        if (preview_busy()) {
          frame_wait_started = esp_timer_get_time();
          vTaskDelay(pdMS_TO_TICKS(20));
          continue;
        }
        if (state == Idle) {
#ifdef ARUKA_VISION_PAN_SEARCH
          if (model_ready) {
            search_started = true;
            char notice[48];
            snprintf(notice, sizeof(notice), "Pan %u/%u: moving", detector.frame_number + 1, PanPositionCount);
            publish(notice);
            const esp_err_t moved = move_pan(detector.frame_number);
            if (stop_requested || disconnected) break;
            if (moved != ESP_OK) {
              ESP_LOGE(TAG, "Pan search stopped: %s", esp_err_to_name(moved));
              publish("Pan PWM fault - Exit", 0, nullptr, nullptr, true);
              break;
            }
            publish("Pan stopped: checking bottle");
            frame_wait_started = esp_timer_get_time();
            discard_after_move = true;
          }
#endif
#if CONFIG_ARUKA_VISION_BENCH
          requested_us = esp_timer_get_time();
#endif
          frame_slot = Requested;
        }
        if (state == Ready) {
#if CONFIG_ARUKA_CAMERA_BENCH
          stats.process(pixels);
#else
#ifdef ARUKA_VISION_PAN_SEARCH
          if (discard_after_move) {
            // The first completed MJPEG frame may have started before the move ended.
            discard_after_move = false;
            requested_us = esp_timer_get_time();
            frame_slot = Requested;
            continue;
          }
#endif
          const int64_t capture = received_us;
          checkpoint(JpegDecode);
          const int64_t decode_started = esp_timer_get_time();
          if (!decode(pixels)) {
            publish("JPEG decode error", 0, nullptr, nullptr, true);
#ifdef ARUKA_VISION_PAN_SEARCH
            if (search_started) break;
#endif
          } else if (!stop_requested && !disconnected) {
            const int64_t jpeg_us = esp_timer_get_time() - decode_started;
            if (first_frame) {
              // Present the first frame before loading or running ESP-DL.
              // Wait for the LCD copy to finish before reusing the preview slot.
              publish("", capture, reinterpret_cast<const uint16_t *>(pixels));
              char message[112];
              snprintf(message, sizeof(message), "U2 first decoded frame: explore=%lld wait=%lld jpeg=%lld ms",
                       (long long)((esp_timer_get_time() - activation_us) / 1000),
                       (long long)((capture - requested_us) / 1000),
                       (long long)(jpeg_us / 1000));
              ESP_LOGI(TAG, "%s", message);
              aruka_diag_event("INFO", "sensor", "camera_first_frame", message);
              while (preview_busy() && !stop_requested && !disconnected)
                vTaskDelay(pdMS_TO_TICKS(20));
              first_frame = false;
            }
            if (!stop_requested && !disconnected && !model_ready) {
              model_ready = detector.start();
              if (!model_ready) {
                detector_failed = true;
                publish("Detection model unavailable", 0, nullptr, nullptr, true);
                break;
              }
              // Inference starts on the next frame so model-load time does not age the result.
            } else if (model_ready) {
#ifdef ARUKA_VISION_PAN_SEARCH
              const bool found = detect(detector, pixels, capture, jpeg_us, requested_us);
              if (found || detector.frame_number == PanPositionCount) {
                // Keep the final preview until Exit or loss of the camera.
                frame_slot = Idle;
                while (!stop_requested && !disconnected) vTaskDelay(pdMS_TO_TICKS(50));
                break;
              }
#else
              detect(detector, pixels, capture, jpeg_us, requested_us);
#endif
            }
          }
#endif
          checkpoint(FrameWait);
          frame_slot = Idle;
          frame_wait_started = esp_timer_get_time();
          frame_warning = false;
        } else if (!frame_warning && esp_timer_get_time() - frame_wait_started > 3000000) {
#ifdef ARUKA_VISION_BOTTLE_BENCH
          if (first_frame && !retried_first_frame) {
            retried_first_frame = true;
            publish("C270: restarting stream");
            aruka_diag_event("WARN", "sensor", "camera_stream_retry", "C270 first frame timed out; reopening stream");
            checkpoint(StreamClose);
            close_camera(stream);
            stream = nullptr;
            frame_slot = Idle;
            if (stop_requested || disconnected) break;
            checkpoint(StreamOpen);
            err = open_camera(camera, &stream);
            if (err != ESP_OK) {
              ESP_LOGW(TAG, "C270 stream retry failed: %s", esp_err_to_name(err));
              aruka_diag_event("WARN", "sensor", "camera_open_failure", esp_err_to_name(err));
              break;
            }
            checkpoint(FrameWait);
            frame_wait_started = esp_timer_get_time();
            publish("C270: waiting after retry");
            continue;
          }
#endif
#if defined(ARUKA_VISION_TIMING_LCD) && !defined(ARUKA_U2_STATIC_IMAGE)
          const unsigned frames = uvc_frames.load(), rejected = uvc_rejected.load();
          const unsigned errors = uvc_errors.load(), overflows = uvc_overflows.load();
          char message[136];
          snprintf(message, sizeof(message), "No MJPEG frame: rx=%u reject=%u usb=%u overflow=%u underflow=%u",
                   frames, rejected, errors, overflows, uvc_underflows.load());
          ESP_LOGW(TAG, "%s", message);
          aruka_diag_event("WARN", "sensor", "camera_no_frames", message);
          snprintf(message, sizeof(message), "Rx:%u Bad:%u USB:%u Ovr:%u", frames, rejected, errors, overflows);
          publish(message, 0, nullptr, nullptr, true);
#else
          publish("No usable MJPEG frames", 0, nullptr, nullptr, true);
          ESP_LOGW(TAG, "No usable 320x240 MJPEG frame within 3 s");
#endif
#if CONFIG_ARUKA_CAMERA_BENCH
          camera_state = "FAULT";
          aruka_diag_event("WARN", "sensor", "camera_no_frames",
                           "U1 no usable 320x240 MJPEG frame within 3 s");
#endif
          frame_warning = true;
#ifdef ARUKA_VISION_PAN_SEARCH
          if (search_started) break;
#endif
        }
        vTaskDelay(pdMS_TO_TICKS(20));
      }
#ifdef ARUKA_VISION_PAN_SEARCH
      if (search_started) {
        // Never resume an interrupted search on camera reconnect.
        checkpoint(StreamClose);
        close_camera(stream);
        frame_slot = Idle;
        if (disconnected && !stop_requested) publish("Camera lost - Exit", 0, nullptr, nullptr, true);
        break;
      }
#endif
#if CONFIG_ARUKA_CAMERA_BENCH
      if (!stop_requested) camera_state = "BLOCKED";
      stats.report(stop_requested ? "stopped" : "disconnected");
#endif
    } else {
      ESP_LOGW(TAG, "Open camera: %s", esp_err_to_name(err));
#if CONFIG_ARUKA_CAMERA_BENCH
      camera_state = "FAULT";
#endif
      char message[96];
      snprintf(message, sizeof(message), "Camera open or start: %s", esp_err_to_name(err));
      aruka_diag_event("WARN", "sensor", "camera_open_failure", message);
    }
    checkpoint(StreamClose);
    close_camera(stream);
    checkpoint(FrameWait);
    frame_slot = Idle;
#if CONFIG_ARUKA_VISION_BENCH
    checkpoint(ModelRelease);
    if (detector_failed) break;
#endif
    if (!stop_requested) {
      publish(err == ESP_OK ? "Camera disconnected" : "Camera open failed - reconnect",
              0, nullptr, nullptr, err != ESP_OK);
#if CONFIG_ARUKA_VISION_BENCH
      if (err == ESP_OK)
        aruka_diag_event("WARN", "sensor", "camera_disconnect", "U2 camera disconnected");
#endif
    }
  }
}

void vision_task(void *) {
  memory("before vision");
  uint8_t *pixels = static_cast<uint8_t *>(
      heap_caps_aligned_alloc(16, Width * Height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  jpeg = static_cast<uint8_t *>(heap_caps_malloc(JpegCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#ifdef ARUKA_U2_STATIC_IMAGE
  extern const uint8_t image_start[] asm("_binary_u2_static_jpg_start");
  extern const uint8_t image_end[] asm("_binary_u2_static_jpg_end");
  jpeg_size = image_end - image_start;
  if (pixels && jpeg && jpeg_size <= JpegCapacity) {
    Detector detector;
    if (detector.start()) {
      memcpy(jpeg, image_start, jpeg_size);
      received_us = esp_timer_get_time();
      checkpoint(JpegDecode);
      const int64_t decode_started = esp_timer_get_time();
      if (decode(pixels)) {
        const int64_t jpeg_us = esp_timer_get_time() - decode_started;
        publish("", received_us, reinterpret_cast<const uint16_t *>(pixels));
        while (preview_busy() && !stop_requested)
          vTaskDelay(pdMS_TO_TICKS(20));
        detect(detector, pixels, received_us, jpeg_us, 0);
      } else {
        publish("Static JPEG decode error", 0, nullptr, nullptr, true);
      }
    } else {
      publish("Detection model unavailable", 0, nullptr, nullptr, true);
    }
    while (!stop_requested) vTaskDelay(pdMS_TO_TICKS(100));
  } else {
    publish("Static JPEG resource failure", 0, nullptr, nullptr, true);
  }
#else
  camera_queue = xQueueCreate(1, sizeof(Camera));
  bool host_created = false;
  if (pixels && jpeg && camera_queue)
    host_created = xTaskCreate(usb_task, "h8_usb", 4096, nullptr, 15, nullptr) == pdPASS;

  if (host_created) {
    while (host_state == Starting) vTaskDelay(pdMS_TO_TICKS(20));
    if (host_state == Online && !stop_requested) {
      uvc_host_driver_config_t config{};
      config.driver_task_stack_size = 4096;
      config.driver_task_priority = 16;
      config.xCoreID = tskNO_AFFINITY;
      config.create_background_task = true;
      config.event_cb = device_event;
      esp_err_t err = uvc_host_install(&config);
      if (err == ESP_OK) {
        ESP_LOGI(TAG, "USB host ready; waiting for a camera (debug via UART0)");
        publish("Waiting for camera");
#if CONFIG_ARUKA_CAMERA_BENCH
        camera_state = "BLOCKED";
#endif
        capture_loop(pixels);
        checkpoint(UvcUninstall);
        while ((err = uvc_host_uninstall()) != ESP_OK) {
          ESP_LOGE(TAG, "UVC uninstall pending: %s", esp_err_to_name(err));
          vTaskDelay(pdMS_TO_TICKS(1000));
        }
      } else {
        ESP_LOGE(TAG, "UVC install: %s", esp_err_to_name(err));
        publish("UVC unavailable - Exit", 0, nullptr, nullptr, true);
#if CONFIG_ARUKA_CAMERA_BENCH
        camera_state = "FAULT";
        aruka_diag_event("ERROR", "sensor", "camera_start_failure", "U1 UVC driver install failed");
#endif
      }
    } else if (!stop_requested) {
      publish("USB host unavailable - Exit", 0, nullptr, nullptr, true);
#if CONFIG_ARUKA_CAMERA_BENCH
      camera_state = "FAULT";
      aruka_diag_event("ERROR", "sensor", "camera_start_failure", "U1 USB host install failed");
#endif
    }
    checkpoint(UsbUninstall);
    host_stop = true;
    while (host_state == Online) vTaskDelay(pdMS_TO_TICKS(20));
  } else {
    ESP_LOGE(TAG, "Unable to allocate H8 buffers, queue or USB event task");
    publish("Vision resources unavailable - Exit", 0, nullptr, nullptr, true);
#if CONFIG_ARUKA_CAMERA_BENCH
    camera_state = "FAULT";
    aruka_diag_event("ERROR", "sensor", "camera_start_failure", "U1 camera resource allocation failed");
#endif
  }

#endif
  checkpoint(BufferRelease);
  portENTER_CRITICAL(&status_lock);
  preview_frame = nullptr;
  portEXIT_CRITICAL(&status_lock);
  while (preview_busy()) vTaskDelay(pdMS_TO_TICKS(20));
  if (camera_queue) {
    vQueueDelete(camera_queue);
    camera_queue = nullptr;
  }
  free(pixels);
  free(jpeg);
  memory("vision released");
  retained_checkpoint = 0;
  running = false;
  vTaskDelete(nullptr);
}
} // namespace

esp_err_t aruka_vision_start(void) {
  if (running) return ESP_ERR_INVALID_STATE;
  activation_us = esp_timer_get_time();
#if CONFIG_ARUKA_CAMERA_BENCH
  camera_state = "INITIALIZING";
#else
  if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < 8 * 1024 * 1024) return ESP_ERR_NO_MEM;
#endif
  publish("Starting USB host");
  stop_requested = false;
  host_stop = false;
  host_state = Starting;
  frame_slot = Idle;
  disconnected = false;
  checkpoint(UsbStart);
  running = true;
  if (xTaskCreate(vision_task, "h8_vision", 16 * 1024, nullptr, 5, nullptr) != pdPASS) {
#if CONFIG_ARUKA_CAMERA_BENCH
    camera_state = "FAULT";
#endif
    running = false;
    retained_checkpoint = 0;
    return ESP_ERR_NO_MEM;
  }
  return ESP_OK;
}

esp_err_t aruka_vision_stop(void) {
  stop_requested = true;
  if (running) return ESP_ERR_NOT_FINISHED;
#if CONFIG_ARUKA_CAMERA_BENCH
  camera_state = "OFF";
#endif
  return ESP_OK;
}

#if CONFIG_ARUKA_CAMERA_BENCH
const char *aruka_vision_camera_state(void) { return camera_state.load(); }
#endif

void aruka_vision_boot_status(char *text, size_t size) {
  const uint32_t saved = retained_checkpoint;
  retained_checkpoint = 0;
  text[0] = '\0';
  const esp_reset_reason_t reason = esp_reset_reason();
  if (reason == ESP_RST_POWERON) {
    nvs_handle_t handle;
    if (nvs_flash_init() == ESP_OK && nvs_open("aruka_h8", NVS_READONLY, &handle) == ESP_OK) {
      char last[80];
      size_t length = sizeof(last);
      if (nvs_get_str(handle, "last_reset", last, &length) == ESP_OK)
        ESP_LOGW(TAG, "Last H8 reset: %s", last);
      nvs_close(handle);
    }
    return;
  }

  const char *stage = "unknown stage";
  static constexpr const char *stages[] = {
      "USB start", "stream open", "frame wait", "JPEG decode",
      "model load", "inference", "cleanup",
      "stream close", "UVC uninstall", "USB uninstall", "buffer release", "model release", "stream start",
  };
  const uint32_t index = saved & 0xffff;
  const bool retained = (saved & 0xffff0000) == CheckpointTag &&
                        index < sizeof(stages) / sizeof(stages[0]);
  if (retained) stage = stages[index];
  const char *cause = nullptr;
  switch (reason) {
    case ESP_RST_PANIC: cause = "panic"; break;
    case ESP_RST_BROWNOUT: cause = "brownout"; break;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: cause = "watchdog"; break;
    case ESP_RST_PWR_GLITCH: cause = "power glitch"; break;
    case ESP_RST_CPU_LOCKUP: cause = "CPU lockup"; break;
    default: break;
  }
  if (!retained && !cause) return;
  ESP_LOGW(TAG, "Reset reason=%d, H8 checkpoint=%s", reason, stage);
  if (cause) snprintf(text, size, "Reset: %s / %s", cause, stage);
  else snprintf(text, size, "Reset %d / %s", reason, stage);
  nvs_handle_t handle;
  if (nvs_flash_init() == ESP_OK && nvs_open("aruka_h8", NVS_READWRITE, &handle) == ESP_OK) {
    esp_err_t err = nvs_set_str(handle, "last_reset", text);
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err != ESP_OK) ESP_LOGW(TAG, "Save H8 reset: %s", esp_err_to_name(err));
    nvs_close(handle);
  }
}

const uint16_t *aruka_vision_take_frame(char *text, size_t size, bool *show_preview,
                                        aruka_detection_t *detection) {
#if CONFIG_ARUKA_CAMERA_BENCH
  const auto now = esp_timer_get_time();
#endif
  portENTER_CRITICAL(&status_lock);
  bool stale = disconnected;
#if CONFIG_ARUKA_CAMERA_BENCH
  stale = stale || (status_received_us && now - status_received_us > DisplayCaptureMaxAgeUs);
#endif
  // U2 samples one frame per inference and keeps the last paired frame on
  // screen until the worker replaces or clears it.
  *show_preview = status_received_us && !stale && !stop_requested;
#ifdef ARUKA_VISION_PAN_SEARCH
  strlcpy(text, stale && status_received_us ? "Waiting for fresh camera frame" : status_text, size);
#else
  strlcpy(text, stale ? "Waiting for fresh camera frame" : status_text, size);
#endif
  const uint16_t *frame = *show_preview ? preview_frame : nullptr;
  if (detection) {
    *detection = {};
#if CONFIG_ARUKA_VISION_BENCH
    if (frame) *detection = latest_detection;
#endif
  }
  preview_frame = nullptr;
  preview_borrowed = frame != nullptr;
  portEXIT_CRITICAL(&status_lock);
  return frame;
}

void aruka_vision_return_frame(void) {
  portENTER_CRITICAL(&status_lock);
  preview_borrowed = false;
  portEXIT_CRITICAL(&status_lock);
}

#if CONFIG_ARUKA_VISION_BENCH
const char *aruka_vision_detection_report(aruka_detection_t *detection, bool *camera_active) {
  const int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&status_lock);
  *detection = latest_detection;
  const bool fault = detection_fault;
  const int64_t preview_capture = status_received_us;
  portEXIT_CRITICAL(&status_lock);
  const bool active = running && !stop_requested;
  const bool connected = !disconnected;
  const bool recent = detection->completed_us && now - detection->completed_us <= ReportMaxAgeUs;
  *camera_active = active && connected && preview_capture && !aruka_vision_static_input();
  if (!stop_requested && fault) return "failure";
  if (!active) return "off";
  if (!connected || (detection->captured_us && !recent)) return "stale";
  if (!detection->captured_us) return "waiting";
  return detection->count ? "detected" : "empty";
}

bool aruka_vision_static_input(void) {
#ifdef ARUKA_U2_STATIC_IMAGE
  return true;
#else
  return false;
#endif
}
#endif
