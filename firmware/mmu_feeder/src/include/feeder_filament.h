/* Filament presence, spool material and spool color are recorded separately
 * so an unknown value can be displayed explicitly. Material and color
 * choices are UI metadata. The settings record stores enum values as bytes,
 * so changing their order affects compatibility.
 */

#ifndef FEEDER_FILAMENT_H
#define FEEDER_FILAMENT_H

typedef enum {
  FEEDER_FILAMENT_UNKNOWN = 0,
  FEEDER_FILAMENT_UNLOADED,
  FEEDER_FILAMENT_LOADED,
  FEEDER_FILAMENT_PRESENCE_COUNT
} feeder_filament_presence_t;

/* Material names follow the Prusa Buddy filament presets. */
typedef enum {
  FEEDER_MATERIAL_UNKNOWN = 0,
  FEEDER_MATERIAL_PLA,
  FEEDER_MATERIAL_PETG,
  FEEDER_MATERIAL_ASA,
  FEEDER_MATERIAL_PC,
  FEEDER_MATERIAL_PVB,
  FEEDER_MATERIAL_ABS,
  FEEDER_MATERIAL_HIPS,
  FEEDER_MATERIAL_PP,
  FEEDER_MATERIAL_FLEX,
  FEEDER_MATERIAL_PA,
  FEEDER_MATERIAL_PPS,
  FEEDER_MATERIAL_PPA,
  FEEDER_MATERIAL_PVA,
  FEEDER_MATERIAL_BVOH,
  FEEDER_MATERIAL_OTHER,
  FEEDER_MATERIAL_COUNT
} feeder_material_t;

typedef enum {
  FEEDER_COLOR_UNKNOWN = 0,
  FEEDER_COLOR_BLACK,
  FEEDER_COLOR_WHITE,
  FEEDER_COLOR_GRAY,
  FEEDER_COLOR_RED,
  FEEDER_COLOR_ORANGE,
  FEEDER_COLOR_YELLOW,
  FEEDER_COLOR_GREEN,
  FEEDER_COLOR_BLUE,
  FEEDER_COLOR_PURPLE,
  FEEDER_COLOR_PINK,
  FEEDER_COLOR_BROWN,
  FEEDER_COLOR_CLEAR,
  FEEDER_COLOR_MULTI,
  FEEDER_COLOR_OTHER,
  FEEDER_COLOR_COUNT
} feeder_color_t;

typedef struct {
  /* Confirmed filament presence or FEEDER_FILAMENT_UNKNOWN when presence
   * has not been established.
   */
  feeder_filament_presence_t presence;
  /* Selected spool material for display and persistence, or
   * FEEDER_MATERIAL_UNKNOWN when unspecified.
   */
  feeder_material_t material;
  /* Selected spool color for display and persistence, or
   * FEEDER_COLOR_UNKNOWN when unspecified.
   */
  feeder_color_t color;
} feeder_filament_t;

#endif
