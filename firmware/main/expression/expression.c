
#include "sdkconfig.h"
#include "expression.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
#include "esp_heap_caps.h"
#include "explore/vision.h"
#endif

#include "bsp/esp-box-3.h"
#include "system/diagnostics.h"
#include "mode_manager/mode_manager.h"
#include "esp_log.h"
#include "lvgl.h"
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
#include "src/misc/cache/instance/lv_image_cache.h"
#endif

static const char * TAG = "ARUKA_EXPR";

// LVGL objects: created only once.
static lv_obj_t * s_face = NULL;
static lv_obj_t * s_features = NULL;
static lv_obj_t * s_left_eye = NULL;
static lv_obj_t * s_right_eye = NULL;
static lv_obj_t * s_mouth = NULL;
static lv_obj_t * s_label = NULL;
static lv_obj_t *s_mode_bar;
static lv_obj_t *s_mode_status;
static aruka_expression_ui_state_t s_ui_state;
static lv_obj_t *s_voice_button;
static lv_obj_t *s_explore_button;
static lv_obj_t *s_exit_button;
static lv_obj_t *s_stop_button;
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
enum { PREVIEW_WIDTH = 200, PREVIEW_HEIGHT = 150 };
static lv_obj_t *s_vision_canvas;
static uint8_t *s_vision_pixels;
static uint32_t s_vision_stride;
#endif
#if CONFIG_ARUKA_MOTOR_BENCH
static lv_obj_t *s_jog_button;

#endif

// Current visual configuration.
static aruka_face_persona_t s_persona = ARUKA_FACE_PERSONA_ALLUKA;

static aruka_face_expression_t s_mode = ARUKA_FACE_DEFAULT;
// Retain the display handle if initialization fails after BSP startup, so a
// retry cannot initialize the LCD/LVGL driver twice.
static lv_display_t * s_display = NULL;
static bool s_initialized = false;

static void face_gesture_cb(lv_event_t *event) {
  lv_indev_t *indev = lv_event_get_indev(event);
  if (!indev) return;

  lv_dir_t direction = lv_indev_get_gesture_dir(indev);
  if (direction != LV_DIR_LEFT && direction != LV_DIR_RIGHT) return;
  lv_indev_wait_release(indev);
  aruka_mode_event_t mode_event = direction == LV_DIR_RIGHT
      ? ARUKA_MODE_EVENT_TOUCH_AUDIO_TEST : ARUKA_MODE_EVENT_TOUCH_EXPLORE;
  esp_err_t err = aruka_mode_manager_post(mode_event);
  if (err != ESP_OK) ESP_LOGW(TAG, "Could not queue face gesture: %s", esp_err_to_name(err));
}

static void mode_button_cb(lv_event_t *event) {
  if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
  aruka_mode_event_t mode_event = (aruka_mode_event_t)(uintptr_t)lv_event_get_user_data(event);
  esp_err_t err = aruka_mode_manager_post(mode_event);
  if (err != ESP_OK) ESP_LOGW(TAG, "Mode button event rejected: %s", esp_err_to_name(err));
}

static lv_obj_t *make_mode_button(lv_obj_t *parent, const char *text,
                                  int x, aruka_mode_event_t event) {
  lv_obj_t *button = lv_button_create(parent);
  lv_obj_set_size(button, 132, 48);
  lv_obj_align(button, LV_ALIGN_BOTTOM_MID, x, -8);
  lv_obj_set_style_radius(button, 12, 0);
  lv_obj_set_style_bg_color(button, lv_color_hex(0x7966A1), LV_STATE_DEFAULT);
  lv_obj_set_style_bg_color(button, lv_color_hex(0x574477), LV_STATE_PRESSED);
  lv_obj_set_style_text_color(button, lv_color_white(), LV_STATE_DEFAULT);
  lv_obj_add_event_cb(button, mode_button_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)event);
  lv_obj_t *label = lv_label_create(button);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  return button;
}

static void set_hidden(lv_obj_t *obj, bool hidden) {
  if (!obj) return;
  lv_obj_set_hidden(obj, hidden);
}

static esp_err_t update_mode_ui(aruka_expression_ui_state_t state, const char *notice) {
  if (!s_initialized || !s_mode_bar) return ESP_ERR_INVALID_STATE;
  if (!bsp_display_lock(1000)) return ESP_ERR_TIMEOUT;
  s_ui_state = state;
  bool idle = state == ARUKA_UI_IDLE;
  bool voice = state == ARUKA_UI_VOICE_ACTIVE;
  bool vision = state == ARUKA_UI_VISION_ACTIVE;
#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
  set_hidden(s_face, vision);
  if (!vision && s_vision_canvas) {
    lv_image_cache_drop(lv_canvas_get_draw_buf(s_vision_canvas));
    lv_obj_delete(s_vision_canvas);
    s_vision_canvas = NULL;
    free(s_vision_pixels);
    s_vision_pixels = NULL;
  }
#endif
  set_hidden(s_voice_button, !(idle || state == ARUKA_UI_AUDIO_ONLY));
  set_hidden(s_explore_button, !idle);
  set_hidden(s_exit_button, !voice);
  set_hidden(s_stop_button, !vision);
#if CONFIG_ARUKA_MOTOR_BENCH
  set_hidden(s_jog_button, !vision);
#endif
  const char *status = notice;
  if (!status) {
    switch (state) {
      case ARUKA_UI_BOOT: status = "Starting..."; break;
      case ARUKA_UI_ACTIVATING: status = "Loading..."; break;
      case ARUKA_UI_VOICE_ACTIVE: status = "Listening"; break;
      case ARUKA_UI_AUDIO_ONLY: status = "Playing reminder..."; break;
      case ARUKA_UI_VISION_ACTIVE:
#if CONFIG_ARUKA_MOTOR_BENCH
        status = "H5 single-motor bench";
#else
        status = "Exploring...";
#endif
        break;
      case ARUKA_UI_RELEASING: status = "Stopping..."; break;
      case ARUKA_UI_IDLE: status = ""; break;
    }
  }
#if CONFIG_ARUKA_VISION_BENCH
  if (vision) status = "";
#endif
  lv_label_set_text(s_mode_status, status);
  set_hidden(s_mode_status, status[0] == '\0');
  bsp_display_unlock();
  return ESP_OK;
}

esp_err_t aruka_expression_set_mode_ui(aruka_expression_ui_state_t state) {
  if (state < ARUKA_UI_BOOT || state > ARUKA_UI_RELEASING) return ESP_ERR_INVALID_ARG;
  return update_mode_ui(state, NULL);
}

void aruka_expression_show_voice_message(const char *message) {
  if (!message || !s_initialized || !bsp_display_lock(1000)) return;
  if (s_ui_state == ARUKA_UI_VOICE_ACTIVE || s_ui_state == ARUKA_UI_AUDIO_ONLY)
    lv_label_set_text(s_mode_status, message);
  bsp_display_unlock();
}

esp_err_t aruka_expression_show_idle_message(const char *message) {
  if (!message) return ESP_ERR_INVALID_ARG;
  return update_mode_ui(ARUKA_UI_IDLE, message);
}

esp_err_t aruka_expression_show_explore_message(const char *message) {
  if (!message) return ESP_ERR_INVALID_ARG;
  return update_mode_ui(ARUKA_UI_VISION_ACTIVE, message);
}

#if CONFIG_ARUKA_CAMERA_BENCH || CONFIG_ARUKA_VISION_BENCH
esp_err_t aruka_expression_show_camera_frame(const char *message,
                                             const uint16_t *pixels,
                                             bool show_preview, const aruka_detection_t *detection) {
  if (!message || !s_initialized) return ESP_ERR_INVALID_ARG;
  if (!bsp_display_lock(100)) return ESP_ERR_TIMEOUT;
  if (s_ui_state != ARUKA_UI_VISION_ACTIVE) {
    bsp_display_unlock();
    return ESP_ERR_INVALID_STATE;
  }

  if (pixels && !s_vision_canvas) {
    s_vision_stride = lv_draw_buf_width_to_stride(PREVIEW_WIDTH, LV_COLOR_FORMAT_RGB565);
    s_vision_pixels = heap_caps_aligned_alloc(
        16, s_vision_stride * PREVIEW_HEIGHT, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_vision_pixels) {
      s_vision_canvas = lv_canvas_create(lv_obj_get_parent(s_mode_bar));
      if (s_vision_canvas) {
        lv_canvas_set_buffer(s_vision_canvas, s_vision_pixels, PREVIEW_WIDTH,
                             PREVIEW_HEIGHT, LV_COLOR_FORMAT_RGB565);
        lv_obj_align(s_vision_canvas, LV_ALIGN_TOP_MID, 0, 4);
        lv_obj_move_to_index(s_vision_canvas, lv_obj_get_index(s_mode_bar));
      } else {
        free(s_vision_pixels);
        s_vision_pixels = NULL;
      }
    }
  }

  if (pixels && s_vision_canvas) {
    for (unsigned y = 0; y < PREVIEW_HEIGHT; ++y) {
      const uint16_t *src = pixels + (y * ARUKA_VISION_HEIGHT / PREVIEW_HEIGHT) * ARUKA_VISION_WIDTH;
      uint16_t *dst = (uint16_t *)(s_vision_pixels + y * s_vision_stride);
      for (unsigned x = 0; x < PREVIEW_WIDTH; ++x)
        dst[x] = src[x * ARUKA_VISION_WIDTH / PREVIEW_WIDTH];
    }
    for (unsigned i = 0; i < detection->count; ++i) {
      const aruka_detection_box_t *box = &detection->boxes[i];
      unsigned x1 = box->x1 * PREVIEW_WIDTH / ARUKA_VISION_WIDTH;
      unsigned y1 = box->y1 * PREVIEW_HEIGHT / ARUKA_VISION_HEIGHT;
      unsigned x2 = box->x2 * PREVIEW_WIDTH / ARUKA_VISION_WIDTH;
      unsigned y2 = box->y2 * PREVIEW_HEIGHT / ARUKA_VISION_HEIGHT;
      uint16_t *top = (uint16_t *)(s_vision_pixels + y1 * s_vision_stride);
      uint16_t *bottom = (uint16_t *)(s_vision_pixels + y2 * s_vision_stride);
      for (unsigned x = x1; x <= x2; ++x) top[x] = bottom[x] = 0x07e0;
      for (unsigned y = y1; y <= y2; ++y) {
        uint16_t *row = (uint16_t *)(s_vision_pixels + y * s_vision_stride);
        row[x1] = row[x2] = 0x07e0;
      }
    }
    lv_obj_invalidate(s_vision_canvas);
    set_hidden(s_vision_canvas, false);
  } else if (!show_preview) {
    set_hidden(s_vision_canvas, true);
  }
  if (pixels && !s_vision_canvas) {
    lv_label_set_text_fmt(s_mode_status, "%s | No preview RAM", message);
    aruka_diag_event("ERROR", "sensor", "camera_preview", "LCD preview allocation failed");
  } else if (strcmp(lv_label_get_text(s_mode_status), message) != 0) {
    lv_label_set_text(s_mode_status, message);
  }
#if CONFIG_ARUKA_CAMERA_BENCH
  set_hidden(s_mode_status, show_preview && s_vision_canvas);
#elif defined(ARUKA_VISION_TIMING_LCD)
  set_hidden(s_mode_status, lv_label_get_text(s_mode_status)[0] == '\0');
#else
  set_hidden(s_mode_status, true);
#endif
  bsp_display_unlock();
  return ESP_OK;
}
#endif

static void setup_object(lv_obj_t * obj) {
  lv_obj_set_style_border_width(obj, 0, 0);
  lv_obj_set_style_shadow_width(obj, 0, 0);
  lv_obj_set_style_pad_all(obj, 0, 0);

  lv_obj_set_scrollable(obj, false);
}

static void draw_oval(lv_obj_t * obj,
                      int width,
                      int height,
                      int x,
                      int y,
                      lv_color_t color) {
  lv_obj_set_size(obj, width, height);
  lv_obj_align(obj, LV_ALIGN_CENTER, x, y);

  lv_obj_set_style_bg_color(obj, color, 0);
  lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);

  lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);

  lv_obj_set_style_border_width(obj, 0, 0);
}

// This callback runs inside LVGL's animation system.
static void face_fade_cb(void * obj, int32_t value) {
  lv_obj_set_style_opa((lv_obj_t *)obj, (lv_opa_t)value, 0);
}

static void animate_face_appearance(void) {
  // Cancel any previous animation on this object.
  lv_anim_delete(s_features, face_fade_cb);

  lv_obj_set_style_opa(s_features, LV_OPA_TRANSP, 0);

  lv_anim_t anim;
  lv_anim_init(&anim);

  lv_anim_set_var(&anim, s_features);
  lv_anim_set_exec_cb(&anim, face_fade_cb);

  lv_anim_set_values(&anim, LV_OPA_TRANSP, LV_OPA_COVER);

  lv_anim_set_duration(&anim, 450);
  if (lv_anim_start(&anim) == NULL) {
    // Allocation failure must never leave a permanently invisible face.
    lv_obj_set_style_opa(s_features, LV_OPA_COVER, 0);
  }
}

static void apply_face(aruka_face_persona_t persona, aruka_face_expression_t mode) {
  bool nanika = (persona == ARUKA_FACE_PERSONA_NANIKA);

  lv_color_t background = nanika ? lv_color_hex(0x101018) : lv_color_hex(0xF2EDF8);

  lv_color_t foreground = nanika ? lv_color_hex(0xF5F1FC) : lv_color_hex(0x7966A1);

  // Background.
  lv_obj_set_style_bg_color(s_face, background, 0);

  lv_obj_set_style_bg_opa(s_face, LV_OPA_COVER, 0);

  // Persona name.
  lv_label_set_text_static(s_label, nanika ? "NANIKA" : "ALLUKA");

  lv_obj_set_style_text_color(s_label, foreground, 0);

  // Eye sizes.
  int eye_width = nanika ? 27 : 23;
  int eye_height = nanika ? 36 : 31;

  // Listening is a temporary visual mode.
  if (mode == ARUKA_FACE_LISTENING) {
    eye_width += 4;
    eye_height += 5;
  }

  draw_oval(s_left_eye, eye_width, eye_height, -46, -12, foreground);

  draw_oval(s_right_eye, eye_width, eye_height, 46, -12, foreground);

  // Default mouth.
  int mouth_width = nanika ? 18 : 35;
  int mouth_height = nanika ? 25 : 9;

  switch (mode) {
    case ARUKA_FACE_DEFAULT:
      break;

    case ARUKA_FACE_LISTENING:
      mouth_width = 15;
      mouth_height = 16;
      break;

    case ARUKA_FACE_WISH_READY:
      mouth_width = 18;
      mouth_height = 25;
      break;

    case ARUKA_FACE_WISH_GRANTED:
      mouth_width = 34;
      mouth_height = 14;
      break;

    default:
      break;
  }

  draw_oval(s_mouth, mouth_width, mouth_height, 0, 46, foreground);
}

esp_err_t aruka_set_face(aruka_face_persona_t persona,
                         aruka_face_expression_t expression) {
  if (!s_initialized) {
    return ESP_ERR_INVALID_STATE;
  }

  if (persona != ARUKA_FACE_PERSONA_ALLUKA && persona != ARUKA_FACE_PERSONA_NANIKA) {
    return ESP_ERR_INVALID_ARG;
  }

  if (expression < ARUKA_FACE_DEFAULT || expression > ARUKA_FACE_WISH_GRANTED) {
    return ESP_ERR_INVALID_ARG;
  }

  // Wish-specific modes belong to Nanika.
  if ((expression == ARUKA_FACE_WISH_READY || expression == ARUKA_FACE_WISH_GRANTED) &&
      persona != ARUKA_FACE_PERSONA_NANIKA) {
    return ESP_ERR_INVALID_ARG;
  }

  if (!bsp_display_lock(1000)) {
    return ESP_ERR_TIMEOUT;
  }

  // An identical refresh should let an in-flight transition finish.
  if (persona == s_persona && expression == s_mode) {
    bsp_display_unlock();
    return ESP_OK;
  }

  bool persona_changed = (persona != s_persona);

  // Remove an old animation before redrawing.
  lv_anim_delete(s_features, face_fade_cb);

  lv_obj_set_style_opa(s_features, LV_OPA_COVER, 0);

  apply_face(persona, expression);

  if (persona_changed) {
    animate_face_appearance();
  }

  s_persona = persona;
  s_mode = expression;

  bsp_display_unlock();

  ESP_LOGI(TAG,
           "Persona=%s, Face=%d",
           persona == ARUKA_FACE_PERSONA_NANIKA ? "NANIKA" : "ALLUKA",
           expression);

  return ESP_OK;
}

esp_err_t aruka_expression_init(void) {
  if (s_face != NULL) {
    return ESP_ERR_INVALID_STATE;
  }

  ESP_LOGI(TAG, "Initializing LVGL display...");
  aruka_log_memory("before display init");

  // This SPI-attached ILI9341 needs DMA-capable RGB565 draw buffers. Keep one
  // 10-line internal DMA buffer to fit the available contiguous internal heap.
  if (s_display == NULL) {
    bsp_display_cfg_t display_cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
        .double_buffer = false,
        .flags = {.buff_dma = true, .buff_spiram = false},
    };
    s_display = bsp_display_start_with_config(&display_cfg);
  }
  aruka_log_memory("after display init");

  if (s_display == NULL) {
    ESP_LOGE(TAG, "Display initialization failed");
    return ESP_FAIL;
  }

  if (!bsp_display_lock(1000)) {
    return ESP_ERR_TIMEOUT;
  }

  lv_obj_t * screen = lv_screen_active();
  aruka_log_memory("before mode UI objects");

  // Full-screen face container.
  s_face = lv_obj_create(screen);

  setup_object(s_face);
  lv_obj_set_gesture_bubble(s_face, false);
  lv_obj_add_event_cb(s_face, face_gesture_cb, LV_EVENT_GESTURE, NULL);

  lv_obj_set_size(s_face,
                  lv_display_get_horizontal_resolution(s_display),
                  lv_display_get_vertical_resolution(s_display));

  lv_obj_center(s_face);

  lv_obj_set_style_radius(s_face, 0, 0);

  // Container for eyes, mouth, and text.
  s_features = lv_obj_create(s_face);
  setup_object(s_features);

  lv_obj_set_size(s_features, lv_pct(100), lv_pct(68));
  lv_obj_align(s_features, LV_ALIGN_TOP_MID, 0, 0);

  lv_obj_set_style_bg_opa(s_features, LV_OPA_TRANSP, 0);

  // Eyes.
  s_left_eye = lv_obj_create(s_features);
  s_right_eye = lv_obj_create(s_features);

  setup_object(s_left_eye);
  setup_object(s_right_eye);

  // Mouth.
  s_mouth = lv_obj_create(s_features);
  setup_object(s_mouth);

  // Persona label.
  s_label = lv_label_create(s_features);

  lv_obj_align(s_label, LV_ALIGN_TOP_MID, 0, 18);

  // Persistent mode controls are siblings of the face container. Face redraws
  // only touch s_features and therefore cannot hide or delete these controls.
  s_mode_bar = lv_obj_create(screen);
  setup_object(s_mode_bar);
  lv_obj_set_size(s_mode_bar, lv_pct(100), 82);
  lv_obj_align(s_mode_bar, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_bg_opa(s_mode_bar, LV_OPA_TRANSP, 0);
  s_mode_status = lv_label_create(s_mode_bar);
  lv_obj_set_width(s_mode_status, lv_pct(95));
  lv_label_set_long_mode(s_mode_status, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_style_text_align(s_mode_status, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(s_mode_status, LV_ALIGN_TOP_MID, 0, 3);
  lv_obj_set_style_text_color(s_mode_status, lv_color_hex(0x7966A1), 0);
  s_voice_button = make_mode_button(s_mode_bar, "Voice", -70, ARUKA_MODE_EVENT_TOUCH_VOICE);
  s_exit_button = make_mode_button(s_mode_bar, "Exit Voice", 0, ARUKA_MODE_EVENT_STOP);
#if CONFIG_ARUKA_MOTOR_BENCH
  s_explore_button = make_mode_button(s_mode_bar, "Motor Bench", 70, ARUKA_MODE_EVENT_TOUCH_EXPLORE);
  s_stop_button = make_mode_button(s_mode_bar, "Stop / Exit", 70, ARUKA_MODE_EVENT_STOP);
  s_jog_button = make_mode_button(s_mode_bar, "Jog A", -70, ARUKA_MODE_EVENT_MOTOR_JOG);
  set_hidden(s_jog_button, true);
#else
  s_explore_button = make_mode_button(s_mode_bar, "Explore", 70, ARUKA_MODE_EVENT_TOUCH_EXPLORE);
  s_stop_button = make_mode_button(s_mode_bar, "Exit Explore", 0, ARUKA_MODE_EVENT_STOP);
#endif
  set_hidden(s_exit_button, true);
  set_hidden(s_stop_button, true);
  set_hidden(s_mode_status, true);

  // First frame: Alluka.
  apply_face(ARUKA_FACE_PERSONA_ALLUKA, ARUKA_FACE_DEFAULT);

  s_persona = ARUKA_FACE_PERSONA_ALLUKA;
  s_mode = ARUKA_FACE_DEFAULT;
  s_initialized = true;

  bsp_display_unlock();
  aruka_log_memory("after mode UI objects");

  (void)aruka_expression_set_mode_ui(ARUKA_UI_BOOT);

  // Turn on LCD backlight.
  esp_err_t ret = bsp_display_backlight_on();

  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Cannot enable backlight: %s", esp_err_to_name(ret));
    return ret;
  }

  ESP_LOGI(TAG, "Alluka face initialized");

  return ESP_OK;
}
