#include "vision.h"
#include "sdkconfig.h"

#include <atomic>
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

#if CONFIG_ARUKA_CAMERA_BENCH
#include "system/diagnostics.h"
#else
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
constexpr size_t JpegCapacity = 64 * 1024;
#if CONFIG_ARUKA_CAMERA_BENCH
constexpr int64_t ResultMaxAgeUs = 3000000;
constexpr int64_t SoakIntervalUs = 60000000;
std::atomic<unsigned> capture_count{0}, rejected_count{0};
unsigned received_sequence;
int64_t activation_us;
std::atomic<const char *> camera_state{"OFF"};
#else
constexpr int64_t ResultMaxAgeUs = 10000000; // Diagnostic limit, never a motion lease.
#endif
enum FrameSlot { Idle, Requested, Writing, Ready };
enum HostState { Starting, Online, Finished, Failed };
enum Checkpoint { UsbStart, StreamOpen, FrameWait, JpegDecode, ModelLoad, Inference, Cleanup };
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
QueueHandle_t camera_queue;
uint8_t *jpeg;
size_t jpeg_size;
int64_t received_us;
portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
char status_text[80] = "Waiting for camera";
int64_t status_received_us;
const uint16_t *preview_frame;
bool preview_borrowed;

void publish(const char *text, int64_t capture = 0, const uint16_t *pixels = nullptr) {
  portENTER_CRITICAL(&status_lock);
  strlcpy(status_text, text, sizeof(status_text));
  status_received_us = capture;
  preview_frame = pixels;
  portEXIT_CRITICAL(&status_lock);
}

bool preview_busy() {
  portENTER_CRITICAL(&status_lock);
  const bool busy = preview_frame || preview_borrowed;
  portEXIT_CRITICAL(&status_lock);
  return busy;
}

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

void usb_task(void *) {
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

void device_event(const uvc_host_driver_event_data_t *event, void *) {
  if (event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) return;
  const auto &device = event->device_connected;
  if (device.uvc_stream_index != 0) return;
  Camera camera{device.dev_addr, device.uvc_stream_index, device.frame_info_num};
  xQueueOverwrite(camera_queue, &camera);
}

void stream_event(const uvc_host_stream_event_data_t *event, void *) {
  if (event->type == UVC_HOST_DEVICE_DISCONNECTED) disconnected = true;
}

bool frame_event(const uvc_host_frame_t *frame, void *) {
  if (stop_requested || disconnected) return true;
  if (!frame->data_len || frame->data_len > JpegCapacity ||
      frame->vs_format.h_res != Width || frame->vs_format.v_res != Height ||
      frame->vs_format.format != UVC_VS_FORMAT_MJPEG) {
#if CONFIG_ARUKA_CAMERA_BENCH
    ++rejected_count;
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
      if (mode.format == UVC_VS_FORMAT_MJPEG && mode.h_res == Width && mode.v_res == Height) {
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
  config.advanced.number_of_frame_buffers = 2;
  config.advanced.frame_size = JpegCapacity;
  config.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  config.advanced.number_of_urbs = 3;
  config.advanced.urb_size = 4096;
  disconnected = false;
  err = uvc_host_stream_open(&config, pdMS_TO_TICKS(3000), stream);
  if (err == ESP_OK && !stop_requested) err = uvc_host_stream_start(*stream);
  if (err == ESP_OK && !stop_requested) {
    uvc_host_stream_format_t actual{};
    err = uvc_host_stream_format_get(*stream, &actual);
    if (err == ESP_OK) {
      ESP_LOGI(TAG, "Negotiated format=%d %ux%u @ %.1f fps", actual.format,
               actual.h_res, actual.v_res, actual.fps);
      if (actual.format != UVC_VS_FORMAT_MJPEG || actual.h_res != Width || actual.v_res != Height)
        err = ESP_ERR_NOT_SUPPORTED;
#if CONFIG_ARUKA_CAMERA_BENCH
      if (err == ESP_OK) {
        char message[96];
        snprintf(message, sizeof(message), "U1 negotiated MJPEG %ux%u at %.1f fps",
                 actual.h_res, actual.v_res, actual.fps);
        aruka_diag_event("INFO", "sensor", "camera_format", message);
      }
#endif
    }
  }
  return err;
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
      publish("JPEG decode error");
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
  std::unique_ptr<dl::Model> model;
  std::unique_ptr<dl::image::ImagePreprocessor> preprocessor;
  std::unique_ptr<dl::detect::yolo11PostProcessor> postprocessor;

  bool start() {
    checkpoint(ModelLoad);
    publish("Loading detection model");
    memory("before model load");
    model.reset(new (std::nothrow) dl::Model(
        reinterpret_cast<const char *>(coco_detect_espdl),
        "coco_detect_yolo11n_320_s8_v1.espdl", fbs::MODEL_LOCATION_IN_FLASH_RODATA,
        0, dl::MEMORY_MANAGER_GREEDY, nullptr, false));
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
    memory("after model load");
    return true;
  }
};

void detect(Detector &detector, uint8_t *pixels) {
  checkpoint(JpegDecode);
  const int64_t capture = received_us;
  const int64_t start = esp_timer_get_time();
  if (!decode(pixels)) {
    publish("JPEG decode error");
    return;
  }
  if (stop_requested || disconnected) return;
  dl::image::img_t image{};
  image.data = pixels;
  image.width = Width;
  image.height = Height;
  image.pix_type = dl::image::DL_IMAGE_PIX_TYPE_RGB565LE;
  const int64_t decoded = esp_timer_get_time();
  checkpoint(Inference);
  detector.preprocessor->preprocess(image);
  detector.model->run();
  detector.postprocessor->clear_result();
  detector.postprocessor->postprocess();
  const auto &results = detector.postprocessor->get_result(Width, Height);
  const int64_t done = esp_timer_get_time();
  if (stop_requested || disconnected) return;

  char label[80] = "No detection";
  float best = 0.0f;
  for (const auto &result : results) {
    if (result.category >= 0 && result.category < 80 && std::isfinite(result.score) &&
        result.score > best && result.score <= 1.0f) {
      best = result.score;
      snprintf(label, sizeof(label), "%s %.0f%%", coco_labels[result.category], 100.0 * best);
    }
  }
  publish(label, capture, reinterpret_cast<const uint16_t *>(pixels));
  ESP_LOGI(TAG, "frame=%lld decode=%lld ms infer=%lld ms age=%lld ms result=%s",
           (long long)capture, (long long)((decoded - start) / 1000),
           (long long)((done - decoded) / 1000), (long long)((done - capture) / 1000), label);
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

void capture_loop(uint8_t *pixels) {
#if !CONFIG_ARUKA_CAMERA_BENCH
  Detector detector;
  bool model_ready = false;
#endif
  while (!stop_requested) {
    Camera camera{};
    if (xQueueReceive(camera_queue, &camera, pdMS_TO_TICKS(100)) != pdTRUE) continue;
#if CONFIG_ARUKA_CAMERA_BENCH
    camera_state = "INITIALIZING";
    CaptureStats stats;
    capture_count = 0;
    rejected_count = 0;
#else
    if (!model_ready) {
      if (!detector.start()) {
        ESP_LOGE(TAG, "YOLO11n tensors or processors unavailable");
        publish("Detection model unavailable");
        break;
      }
      model_ready = true;
    }
#endif
    if (stop_requested) break;
    uvc_host_stream_hdl_t stream = nullptr;
    checkpoint(StreamOpen);
    esp_err_t err = open_camera(camera, &stream);
    if (err == ESP_OK) {
      checkpoint(FrameWait);
#if CONFIG_ARUKA_CAMERA_BENCH
      publish("Waiting for first camera frame");
#else
      publish("Waiting for first detection");
      bool logged_model = false;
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
        if (state == Idle) frame_slot = Requested;
        if (state == Ready) {
#if CONFIG_ARUKA_CAMERA_BENCH
          stats.process(pixels);
#else
          detect(detector, pixels);
          if (!logged_model) {
            memory("after first inference attempt");
            logged_model = true;
          }
#endif
          checkpoint(FrameWait);
          frame_slot = Idle;
          frame_wait_started = esp_timer_get_time();
          frame_warning = false;
        } else if (!frame_warning && esp_timer_get_time() - frame_wait_started > 3000000) {
          publish("No usable MJPEG frames");
          ESP_LOGW(TAG, "No usable 320x240 MJPEG frame within 3 s");
#if CONFIG_ARUKA_CAMERA_BENCH
          camera_state = "FAULT";
          aruka_diag_event("WARN", "sensor", "camera_no_frames",
                           "U1 no usable 320x240 MJPEG frame within 3 s");
#endif
          frame_warning = true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
      }
#if CONFIG_ARUKA_CAMERA_BENCH
      if (!stop_requested) camera_state = "BLOCKED";
      stats.report(stop_requested ? "stopped" : "disconnected");
#endif
    } else {
      ESP_LOGW(TAG, "Open camera: %s", esp_err_to_name(err));
#if CONFIG_ARUKA_CAMERA_BENCH
      camera_state = "FAULT";
      char message[96];
      snprintf(message, sizeof(message), "U1 camera open: %s", esp_err_to_name(err));
      aruka_diag_event("WARN", "sensor", "camera_open_failure", message);
#endif
    }
    checkpoint(Cleanup);
    close_camera(stream);
    checkpoint(FrameWait);
    frame_slot = Idle;
    if (!stop_requested)
      publish(err == ESP_OK ? "Camera disconnected" : "Camera open failed - reconnect");
  }
}

void vision_task(void *) {
  memory("before vision");
  uint8_t *pixels = static_cast<uint8_t *>(
      heap_caps_aligned_alloc(16, Width * Height * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  jpeg = static_cast<uint8_t *>(heap_caps_malloc(JpegCapacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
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
        checkpoint(Cleanup);
        while ((err = uvc_host_uninstall()) != ESP_OK) {
          ESP_LOGE(TAG, "UVC uninstall pending: %s", esp_err_to_name(err));
          vTaskDelay(pdMS_TO_TICKS(1000));
        }
      } else {
        ESP_LOGE(TAG, "UVC install: %s", esp_err_to_name(err));
        publish("UVC unavailable - Exit");
#if CONFIG_ARUKA_CAMERA_BENCH
        camera_state = "FAULT";
        aruka_diag_event("ERROR", "sensor", "camera_start_failure", "U1 UVC driver install failed");
#endif
      }
    } else if (!stop_requested) {
      publish("USB host unavailable - Exit");
#if CONFIG_ARUKA_CAMERA_BENCH
      camera_state = "FAULT";
      aruka_diag_event("ERROR", "sensor", "camera_start_failure", "U1 USB host install failed");
#endif
    }
    host_stop = true;
    while (host_state == Online) vTaskDelay(pdMS_TO_TICKS(20));
  } else {
    ESP_LOGE(TAG, "Unable to allocate H8 buffers, queue or USB event task");
    publish("Vision resources unavailable - Exit");
#if CONFIG_ARUKA_CAMERA_BENCH
    camera_state = "FAULT";
    aruka_diag_event("ERROR", "sensor", "camera_start_failure", "U1 camera resource allocation failed");
#endif
  }

  checkpoint(Cleanup);
  portENTER_CRITICAL(&status_lock);
  preview_frame = nullptr;
  portEXIT_CRITICAL(&status_lock);
  while (preview_busy()) vTaskDelay(pdMS_TO_TICKS(20));
  if (camera_queue) vQueueDelete(camera_queue);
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
#if CONFIG_ARUKA_CAMERA_BENCH
  activation_us = esp_timer_get_time();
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

const uint16_t *aruka_vision_take_frame(char *text, size_t size, bool *show_preview) {
  const auto now = esp_timer_get_time();
  portENTER_CRITICAL(&status_lock);
  const bool stale = status_received_us &&
                     (disconnected || now - status_received_us > ResultMaxAgeUs);
  *show_preview = status_received_us && !stale;
  strlcpy(text, stale ? "Waiting for fresh camera frame" : status_text, size);
  const uint16_t *frame = *show_preview ? preview_frame : nullptr;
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
