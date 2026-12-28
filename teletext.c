#include "teletext.h"

/* Needed before teletext_glyphs.h */
#include <stdint.h>

/* Teletext raw glyph data.
 * With thanks,
 * from B-em v2.2. (Called bbctext.h there.)
 * GPL licensed.
 * (c) Sarah Walker.
 */
#include "teletext_glyphs.h"

#include "render.h"
#include "util.h"
#include "video.h"

#include <assert.h>
#include <string.h>

/* Used for stretching 12 pixels wide into 16. */
static const uint8_t k_stretch_data[] = {
  0,  255, 0,  0,
  0,  85,  1,  170,
  1,  170, 2,  85,
  2,  255, 0,  0,

  3,  255, 0,  0,
  3,  85,  4,  170,
  4,  170, 5,  85,
  5,  255, 0,  0,

  6,  255, 0,  0,
  6,  85,  7,  170,
  7,  170, 8,  85,
  8,  255, 0,  0,

  9,  255, 0,  0,
  9,  85,  10, 170,
  10, 170, 11, 85,
  11, 255, 0,  0,
};

static int s_teletext_was_generated;

static uint8_t s_teletext_generated_glyphs[96 * 16 * 20];
static uint8_t s_teletext_generated_gfx[96 * 16 * 20];
static uint8_t s_teletext_generated_sep_gfx[96 * 16 * 20];


struct teletext_struct {
  struct render_character_2MHz render_character_2MHz_black;
  uint32_t background_color;
  uint8_t data_pipeline[3];
  uint8_t dispen_pipeline[2];
  uint32_t palette[8];
  uint32_t flash_count;
  int flash_visible_this_frame;
  uint32_t scanline;
  uint8_t* p_active_characters;
  int is_graphics_active;
  int is_separated_active;
  int is_concealed;
  int double_active;
  int flash_active;
  int had_double_active_this_row;
  int second_character_row_of_double;
  uint32_t fg_color;
  uint32_t bg_color;
  int is_hold_graphics;
  uint8_t* p_held_character;
  int crtc_ra0;
  int is_isv;
  int curr_dispen;
  uint8_t* p_render_character;
  uint32_t render_fg_color;
};

static void
teletext_draw_block(uint8_t* p_glyph,
                    uint32_t x,
                    uint32_t y,
                    uint32_t w,
                    uint32_t h) {
  uint32_t i_width;
  uint32_t i_height;

  for (i_height = 0; i_height < h; ++i_height) {
    for (i_width = 0; i_width < w; ++i_width) {
      p_glyph[((y + i_height) * 6) + x + i_width] = 1;
    }
  }
}

static void
teletext_double_up_pixels(uint8_t* p_dest, uint8_t* p_src) {
  uint32_t x;
  uint32_t y;
  for (y = 0; y < 10; ++y) {
    for (x = 0; x < 6; ++x) {
      uint8_t* p_pixel_block = (p_dest + (y * 12 * 2) + (x * 2));
      uint8_t val = p_src[(y * 6) + x];
      *p_pixel_block = val;
      *(p_pixel_block + 1) = val;
      *(p_pixel_block + 12) = val;
      *(p_pixel_block + 12 + 1) = val;
    }
  }
}

static void
teletext_stretch_12_to_16(uint8_t* p_dest, uint8_t* p_src) {
  uint32_t x;
  uint32_t y;
  for (y = 0; y < 20; ++y) {
    const uint8_t* p_stretch_data = &k_stretch_data[0];
    for (x = 0; x < 16; ++x) {
      uint8_t val = (p_src[p_stretch_data[0]] * p_stretch_data[1]);
      val += (p_src[p_stretch_data[2]] * p_stretch_data[3]);
      *p_dest++ = val;
      p_stretch_data += 4;
    }
    p_src += 12;
  }
}

static void
teletext_smooth_diagonals(uint8_t* p_dest, uint8_t* p_src) {
  uint32_t x;
  uint32_t y;

  (void) memcpy(p_dest, p_src, (12 * 20));

  /* NOTE: could visit less rows / columns here but keeping it simple. */
  for (y = 1; y < 19; ++y) {
    for (x = 1; x < 11; ++x) {
      uint8_t* p_pixel = (p_src + (y * 12) + x);
      int up = *(p_pixel - 12);
      int down = *(p_pixel + 12);
      int left = *(p_pixel - 1);
      int right = *(p_pixel + 1);
      int down_left = *(p_pixel + 11);
      int up_right = *(p_pixel - 11);
      int down_right = *(p_pixel + 13);
      int up_left = *(p_pixel - 13);
      int smooth = 0;
      if (down && left && !down_left) {
        smooth = 1;
      }
      if (up && right && !up_right) {
        smooth = 1;
      }
      if (down && right && !down_right) {
        smooth = 1;
      }
      if (up && left && !up_left) {
        smooth = 1;
      }
      if (smooth) {
        p_dest[(y * 12) + x] = 1;
      }
    }
  }
}

static void
teletext_generate(void) {
  uint32_t i;

  s_teletext_was_generated = 1;

  /* Make the ROM glyphs pretty. */
  for (i = 0; i < 96; ++i) {
    uint8_t double_glyph[12 * 20];
    uint8_t pretty_glyph[12 * 20];
    uint8_t* p_glyph = &teletext_characters[i * 60];

    /* 6x10 to 12x20. */
    teletext_double_up_pixels(&double_glyph[0], p_glyph);

    /* Smooth the diagonals. */
    teletext_smooth_diagonals(&pretty_glyph[0], &double_glyph[0]);

    /* Stretch 12 pixels wide to 16, with anti-aliasing. */
    teletext_stretch_12_to_16(&s_teletext_generated_glyphs[i * 320],
                              &pretty_glyph[0]);
  }

  /* 0x40 - 0x5F in graphics modes use the character glyph. */
  (void) memcpy(&s_teletext_generated_gfx[(0x40 - 0x20) * 320],
                &s_teletext_generated_glyphs[(0x40 - 0x20) * 320],
                (0x20 * 320));
  (void) memcpy(&s_teletext_generated_sep_gfx[(0x40 - 0x20) * 320],
                &s_teletext_generated_glyphs[(0x40 - 0x20) * 320],
                (0x20 * 320));

  /* Generate the graphics glphys, which are on a 2x3 grid. */
  for (i = 0; i < 0x40; ++i) {
    uint8_t glyph_index;
    uint8_t gfx_buf[6 * 10];
    uint8_t sep_gfx_buf[6 * 10];
    uint8_t doubled_gfx_glyph[12 * 20];

    (void) memset(gfx_buf, '\0', sizeof(gfx_buf));
    (void) memset(sep_gfx_buf, '\0', sizeof(sep_gfx_buf));

    if (i & 0x01) {
      teletext_draw_block(&gfx_buf[0], 0, 0, 3, 3);
      teletext_draw_block(&sep_gfx_buf[0], 1, 0, 2, 2);
    }
    if (i & 0x02) {
      teletext_draw_block(&gfx_buf[0], 3, 0, 3, 3);
      teletext_draw_block(&sep_gfx_buf[0], 4, 0, 2, 2);
    }
    if (i & 0x04) {
      teletext_draw_block(&gfx_buf[0], 0, 3, 3, 4);
      teletext_draw_block(&sep_gfx_buf[0], 1, 3, 2, 3);
    }
    if (i & 0x08) {
      teletext_draw_block(&gfx_buf[0], 3, 3, 3, 4);
      teletext_draw_block(&sep_gfx_buf[0], 4, 3, 2, 3);
    }
    if (i & 0x10) {
      teletext_draw_block(&gfx_buf[0], 0, 7, 3, 3);
      teletext_draw_block(&sep_gfx_buf[0], 1, 7, 2, 2);
    }
    if (i & 0x20) {
      teletext_draw_block(&gfx_buf[0], 3, 7, 3, 3);
      teletext_draw_block(&sep_gfx_buf[0], 4, 7, 2, 2);
    }

    glyph_index = i;
    if (i >= 0x20) {
      glyph_index += 0x20;
    }

    teletext_double_up_pixels(&doubled_gfx_glyph[0], &gfx_buf[0]);
    teletext_stretch_12_to_16(&s_teletext_generated_gfx[glyph_index * 320],
                              &doubled_gfx_glyph[0]);

    teletext_double_up_pixels(&doubled_gfx_glyph[0], &sep_gfx_buf[0]);
    teletext_stretch_12_to_16(&s_teletext_generated_sep_gfx[glyph_index * 320],
                              &doubled_gfx_glyph[0]);
  }
}

static inline void
teletext_set_active_characters(struct teletext_struct* p_teletext) {
  if (p_teletext->is_graphics_active) {
    if (p_teletext->is_separated_active) {
      p_teletext->p_active_characters = &s_teletext_generated_sep_gfx[0];
    } else {
      p_teletext->p_active_characters = &s_teletext_generated_gfx[0];
    }
  } else {
    p_teletext->p_active_characters = &s_teletext_generated_glyphs[0];
  }
}

static inline void
teletext_reset_scanline_state(struct teletext_struct* p_teletext) {
  p_teletext->is_graphics_active = 0;
  p_teletext->is_separated_active = 0;
  p_teletext->is_concealed = 0;
  p_teletext->double_active = 0;
  p_teletext->flash_active = 0;
  p_teletext->fg_color = p_teletext->palette[7];
  p_teletext->bg_color = p_teletext->palette[0];
  p_teletext->is_hold_graphics = 0;
  /* This is space. */
  p_teletext->p_held_character = &s_teletext_generated_glyphs[0];

  teletext_set_active_characters(p_teletext);
}

static inline void
teletext_advance_scanline(struct teletext_struct* p_teletext) {
  p_teletext->scanline++;
  if (p_teletext->scanline == 10) {
    p_teletext->scanline = 0;
    if (p_teletext->second_character_row_of_double) {
      p_teletext->second_character_row_of_double = 0;
    } else if (p_teletext->had_double_active_this_row) {
      p_teletext->second_character_row_of_double = 1;
    }
    p_teletext->had_double_active_this_row = 0;
  }
}

static inline void
teletext_new_frame_started(struct teletext_struct* p_teletext) {
  p_teletext->scanline = 0;
  p_teletext->second_character_row_of_double = 0;
  p_teletext->had_double_active_this_row = 0;

  /* Flash counter is a simple 6 bits on the silicon.
   * See SAA5050 reverse engineering thead:
   * https://stardot.org.uk/forums/viewtopic.php?t=21608
   */
  p_teletext->flash_count++;
  p_teletext->flash_count &= 63;
  p_teletext->flash_visible_this_frame = (p_teletext->flash_count >= 16);
}

static void
teletext_generate_black_character(struct teletext_struct* p_teletext) {
  uint32_t i;
  uint32_t rgba = (0xff000000 | p_teletext->background_color);

  for (i = 0; i < 8; ++i) {
    p_teletext->render_character_2MHz_black.host_pixels[i] = rgba;
  }

}

struct teletext_struct*
teletext_create(void) {
  uint32_t i;
  struct teletext_struct* p_teletext;

  if (!s_teletext_was_generated) {
    teletext_generate();
  }

  p_teletext = util_mallocz(sizeof(struct teletext_struct));

  p_teletext->flash_count = 0;
  p_teletext->scanline = 0;

  for (i = 0; i < 8; ++i) {
    uint32_t color = 0;
    if (i & 1) {
      color |= 0x010000;
    }
    if (i & 2) {
      color |= 0x000100;
    }
    if (i & 4) {
      color |= 0x000001;
    }
    p_teletext->palette[i] = color;
  }

  /* This uses the palette. */
  teletext_reset_scanline_state(p_teletext);
  teletext_new_frame_started(p_teletext);

  p_teletext->background_color = 0;
  teletext_generate_black_character(p_teletext);

  return p_teletext;
}

void
teletext_destroy(struct teletext_struct* p_teletext) {
  util_free(p_teletext);
}

void
teletext_set_black_rgb(struct teletext_struct* p_teletext, uint32_t rgb) {
  p_teletext->background_color = rgb;
  teletext_generate_black_character(p_teletext);
}

static inline void
teletext_handle_control_character(struct teletext_struct* p_teletext,
                                  uint8_t src_char) {
  switch (src_char) {
  case 0x00:
    /* NOTE: SAA5050 appears to be a pre-2.5 presentation level, which doesn't
     * have the ability to select black.
     * See: https://www.etsi.org/deliver/etsi_i_ets/300700_300799/300706/01_60/ets_300706e01p.pdf
     */
    break;
  case 0x01:
  case 0x02:
  case 0x03:
  case 0x04:
  case 0x05:
  case 0x06:
  case 0x07:
    p_teletext->is_graphics_active = 0;
    p_teletext->fg_color = p_teletext->palette[src_char];
    if (p_teletext->is_concealed) {
      p_teletext->is_concealed = 0;
      /* Current character remains concealed. */
      p_teletext->render_fg_color = p_teletext->bg_color;
    }
    break;
  case 0x08:
    p_teletext->flash_active = 1;
    break;
  case 0x09:
    p_teletext->flash_active = 0;
    break;
  case 0x0C:
    p_teletext->double_active = 0;
    break;
  case 0x0D:
    p_teletext->double_active = 1;
    /* The SAA5050 latches double height for the whole character row, not just
     * its last scanline. The first scanline of the row does not set the latch.
     */
    if (p_teletext->scanline != 0) {
      p_teletext->had_double_active_this_row = 1;
    }
    break;
  case 0x10:
    /* Can't select black graphics -- see above. */
    break;
  case 0x11:
  case 0x12:
  case 0x13:
  case 0x14:
  case 0x15:
  case 0x16:
  case 0x17:
    p_teletext->is_graphics_active = 1;
    p_teletext->fg_color = p_teletext->palette[(src_char & 7)];
    if (p_teletext->is_concealed) {
      p_teletext->is_concealed = 0;
      /* Current character remains concealed. */
      p_teletext->render_fg_color = p_teletext->bg_color;
    }
    break;
  case 0x18:
    /* Not commonly seen but needed e.g. by the JCB Digger MODE7 intro
     * animation.
     */
    p_teletext->is_concealed = 1;
    break;
  case 0x19:
    p_teletext->is_separated_active = 0;
    break;
  case 0x1A:
    p_teletext->is_separated_active = 1;
    break;
  case 0x1C:
    p_teletext->bg_color = p_teletext->palette[0];
    break;
  case 0x1D:
    p_teletext->bg_color = p_teletext->fg_color;
    break;
  case 0x1E:
    p_teletext->is_hold_graphics = 1;
    break;
  case 0x1F:
    p_teletext->is_hold_graphics = 0;
    break;
  }

  teletext_set_active_characters(p_teletext);
}

static inline void
teletext_do_data_byte(struct teletext_struct* p_teletext, uint8_t data) {
  /* Foreground color and active characters are set-after so load them before
   * potentially processing a control code.
   */
  int is_hold_graphics = p_teletext->is_hold_graphics;
  p_teletext->render_fg_color = p_teletext->fg_color;

  data &= 0x7F;

  if (data >= 0x20) {
    uint8_t* p_render_character = p_teletext->p_active_characters;
    p_render_character += (320 * (data - 0x20));
    p_teletext->p_render_character = p_render_character;
    /* EMU NOTE: from the Teletext spec, "the "Held-Mosaic" character inserted
     * is the most recent mosaics character with bit 6 = '1' in its code on
     * that row".
     * This mostly matches the chip in the beeb, but one notable exception is
     * that control codes _outside_ of hold graphics reset the held character
     * to space.
     * Also: "The "Held-Mosaic" character is reset to "SPACE" at the start of
     * each row, on a change of alphanumeric/mosaics mode..."
     */
    if (p_teletext->is_graphics_active) {
      if (data & 0x20) {
        p_teletext->p_held_character = p_render_character;
      }
    } else {
      p_teletext->p_held_character = &s_teletext_generated_glyphs[0];
    }
  } else {
    uint8_t* p_held_character = p_teletext->p_held_character;
    int is_graphics_active = p_teletext->is_graphics_active;
    int is_double_active = p_teletext->double_active;

    teletext_handle_control_character(p_teletext, data);
    /* Hold on is set-at and hold off is set-after. */
    is_hold_graphics |= p_teletext->is_hold_graphics;
    if (is_graphics_active &&
        is_hold_graphics &&
        (p_teletext->double_active == is_double_active)) {
      p_teletext->p_render_character = p_held_character;
    } else {
      p_teletext->p_render_character = &s_teletext_generated_glyphs[0];
      p_teletext->p_held_character = &s_teletext_generated_glyphs[0];
    }
  }
}

void
teletext_data(struct teletext_struct* p_teletext, uint8_t data, int is_dispen) {
  /* This function handles the pipelining of incoming signals, which is to say
   * that in real hardware, incoming signals have their visible effect some
   * number of cycles after initial receipt.
   * There are two components potentially involved in the pipelining: the
   * IC15 latch (between the 6845 and SAA5050) and the SAA5050 chip itself.
   * In addition to the pipelining, the beeb teletext mode also uses 6845
   * "skew", which delays the 6845 DISPEN signal by 1 clock.
   * All together, the data bytes appear to hit the screen 3 clocks after the
   * 6845 selects them, and the display enable triggers after 1 clock of 6845
   * skew and 2 clocks of pipeline latency.
   */
  uint8_t queue_data = p_teletext->data_pipeline[0];
  int is_pipelined_dispen = p_teletext->dispen_pipeline[0];

  /* NOTE: this logic is outside the SAA5050 chip, but put here in the
   * pipeline handling logic for convenience.
   * A logic gate in IC37 and IC36 is used to set bit 6 in the pipelined data
   * byte if current DISPEN is low. This has the effect of avoiding control
   * codes in the off-screen data bytes leading up to the start of a line.
   */
  if (!is_dispen) {
    p_teletext->data_pipeline[2] |= 0x40;
  }

  teletext_do_data_byte(p_teletext, queue_data);

  p_teletext->data_pipeline[0] = p_teletext->data_pipeline[1];
  p_teletext->data_pipeline[1] = p_teletext->data_pipeline[2];
  p_teletext->data_pipeline[2] = data;

  /* The SAA5050 end-of-scanline logic triggers on LOSE going low, which is
   * connected to the 6845 DISPEN.
   * The logic is not simple.
   * For the per-scanline state (colors, graphics mode, etc.) to be reset,
   * the LOSE pin needs to be low for at least 2 cycles. We model this.
   * For the scanline counter to increment, there is a complicated interplay
   * between DEW (wired to hsync) and LOSE. Approximately: DEW resets a
   * 1/4 speed (1MHz / 4) clock that looks for LOSE being low. If LOSE is
   * only low briefly, the 1/4 speed clocking might actually miss it! We
   * do not model this, but if DISPEN is only low for 1 clock, we don't
   * advance the scanline counter.
   * We should also hold the scanline state in reset for the duration of LOSE
   * being low, but we currently only trigger on the negative going edge.
   */
  if ((is_pipelined_dispen == 0) &&
      (p_teletext->dispen_pipeline[1] == 0) &&
      (p_teletext->curr_dispen == 1)) {
    teletext_reset_scanline_state(p_teletext);
    teletext_advance_scanline(p_teletext);
  }
  p_teletext->curr_dispen = is_pipelined_dispen;

  p_teletext->dispen_pipeline[0] = p_teletext->dispen_pipeline[1];
  p_teletext->dispen_pipeline[1] = is_dispen;
}

void
teletext_render(struct teletext_struct* p_teletext,
                int is_odd_tick,
                struct render_character_2MHz* p_out,
                struct render_character_2MHz* p_next_out) {
  uint32_t i;
  uint32_t src_data_scanline;
  int do_render_rounded_scanline;
  uint8_t* p_src_data = p_teletext->p_render_character;
  uint32_t render_fg_color = p_teletext->render_fg_color;
  uint32_t bg_color = p_teletext->bg_color;
  /* Palette colors have channels of 0 or 1, so blending val with fg and
   * (255 - val) with bg picks, per channel, 0, val, ~val or 255. That's the
   * bg mask, with val's bits flipped in the channels where fg and bg differ.
   */
  uint32_t base_color = ((bg_color * 255) | 0xff000000);
  uint32_t diff_mask = ((render_fg_color ^ bg_color) * 255);
  struct render_character_2MHz* p_black =
      &p_teletext->render_character_2MHz_black;

  if (!p_teletext->curr_dispen) {
    if (p_out) {
      *p_out = *p_black;
    }
    if (p_next_out) {
      *p_next_out = *p_black;
    }
    return;
  }

  if ((p_teletext->flash_active && !p_teletext->flash_visible_this_frame) ||
      (p_teletext->second_character_row_of_double &&
       !p_teletext->double_active)) {
    /* Re-route to space. */
    p_src_data = &s_teletext_generated_glyphs[0];
  }

  if (p_teletext->is_concealed) {
    /* Re-route to space. */
    p_src_data = &s_teletext_generated_glyphs[0];
  }

  src_data_scanline = p_teletext->scanline;
  if (!p_teletext->double_active) {
    src_data_scanline *= 2;
  } else {
    if (p_teletext->second_character_row_of_double) {
      src_data_scanline += 10;
    }
  }

  /* Handle non-interlaced teletext (the glyphs end up weird because character
   * rounded scanline rows aren't selected correctly).
   */
  do_render_rounded_scanline = 0;
  if (!p_teletext->is_isv &&
      p_teletext->crtc_ra0 &&
      !p_teletext->double_active) {
    do_render_rounded_scanline = 1;
  }

  /* Handle interlaced rendering. This is a non-default configuration where
   * the renderer only rasters every other line in the canvas.
   */
  if ((p_next_out == NULL) &&
      p_teletext->crtc_ra0 &&
      !p_teletext->double_active) {
    do_render_rounded_scanline = 1;
  }

  if (do_render_rounded_scanline) {
    src_data_scanline++;
  }

  assert(src_data_scanline < 20);
  p_src_data += (src_data_scanline * 16);

  if (is_odd_tick) {
    p_src_data += 8;
  }

  for (i = 0; i < 8; ++i) {
    uint32_t val = p_src_data[i];
    p_out->host_pixels[i] = (base_color ^ ((val * 0x01010101) & diff_mask));
  }

  p_out = p_next_out;
  if (p_out == NULL) {
    return;
  }

  /* Another condition to handle non-interlaced teletext. */
  if (p_teletext->is_isv && !p_teletext->double_active) {
    p_src_data += 16;
  }

  for (i = 0; i < 8; ++i) {
    uint32_t val = p_src_data[i];
    p_out->host_pixels[i] = (base_color ^ ((val * 0x01010101) & diff_mask));
  }
}

void
teletext_RA_ISV_changed(struct teletext_struct* p_teletext,
                        uint8_t ra,
                        int is_isv) {
  p_teletext->crtc_ra0 = (ra & 1);
  p_teletext->is_isv = is_isv;
}

void
teletext_VSYNC_changed(struct teletext_struct* p_teletext, int value) {
  /* TODO: we've currently only wired this up to VSYNC lower but it will
   * suffice.
   */
  (void) value;

  /* NOTE: the reverse engineered SAA5050 schematic suggests that the scanline
   * counter is in fact held low while the VSYNC signal is asserted. i.e. it
   * is level triggered whereas here we are edge triggered.
   * Practically they are similar because it is unusual to be rendering pixel
   * output while vsync is active!
   */
  teletext_new_frame_started(p_teletext);
}
