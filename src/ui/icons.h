// icons.h — Lucide ikon fontunun (ISC lisansı, assets/fonts/lucide.ttf) kod noktaları.
//
// Her makro, ikonun UTF-8 kodlanmış karakteridir; metin içinde kullanılır:
//   ImGui::Button(ICON_SAVE " Kaydet");
// Font, Inter ile birleştirilerek (merge) yüklenir (ui/fonts.cpp).
// Yeni ikon: assets/fonts ile gelen lucide-static paketindeki codepoints.json.
#pragma once

#define ICON_BOX                     "\xEE\x81\xA1" // U+E061
#define ICON_BOXES                   "\xEE\x8B\x90" // U+E2D0
#define ICON_FOLDER_OPEN             "\xEE\x89\x87" // U+E247
#define ICON_SAVE                    "\xEE\x85\x8D" // U+E14D
#define ICON_DOWNLOAD                "\xEE\x82\xB2" // U+E0B2
#define ICON_UPLOAD                  "\xEE\x86\x9E" // U+E19E
#define ICON_IMAGE                   "\xEE\x83\xB6" // U+E0F6
#define ICON_CAMERA                  "\xEE\x81\xA4" // U+E064
#define ICON_SUN                     "\xEE\x85\xB8" // U+E178
#define ICON_LAMP                    "\xEE\x8B\x98" // U+E2D8
#define ICON_LIGHTBULB               "\xEE\x87\x82" // U+E1C2
#define ICON_SPARKLES                "\xEE\x90\x92" // U+E412
#define ICON_STAR                    "\xEE\x85\xB6" // U+E176
#define ICON_PALETTE                 "\xEE\x87\x9D" // U+E1DD
#define ICON_LAYERS                  "\xEE\x94\xA9" // U+E529
#define ICON_EYE                     "\xEE\x82\xBA" // U+E0BA
#define ICON_EYE_OFF                 "\xEE\x82\xBB" // U+E0BB
#define ICON_TRASH_2                 "\xEE\x86\x8E" // U+E18E
#define ICON_COPY                    "\xEE\x82\x9E" // U+E09E
#define ICON_UNDO_2                  "\xEE\x8A\xA1" // U+E2A1
#define ICON_REDO_2                  "\xEE\x8A\xA0" // U+E2A0
#define ICON_MOVE                    "\xEE\x84\xA1" // U+E121
#define ICON_MOVE_3D                 "\xEE\x8B\xA5" // U+E2E5
#define ICON_SCALE_3D                "\xEE\x8B\xAB" // U+E2EB
#define ICON_ROTATE_3D               "\xEE\x8B\xAA" // U+E2EA
#define ICON_MAXIMIZE                "\xEE\x84\x92" // U+E112
#define ICON_FOCUS                   "\xEE\x8A\x9E" // U+E29E
#define ICON_APERTURE                "\xEE\x81\x80" // U+E040
#define ICON_SEARCH                  "\xEE\x85\x91" // U+E151
#define ICON_X                       "\xEE\x86\xB2" // U+E1B2
#define ICON_CHECK                   "\xEE\x81\xAC" // U+E06C
#define ICON_PLAY                    "\xEE\x84\xBC" // U+E13C
#define ICON_PAUSE                   "\xEE\x84\xAE" // U+E12E
#define ICON_SQUARE                  "\xEE\x85\xA7" // U+E167
#define ICON_CIRCLE_STOP             "\xEE\x82\x83" // U+E083
#define ICON_SETTINGS                "\xEE\x85\x94" // U+E154
#define ICON_SLIDERS_HORIZONTAL      "\xEE\x8A\x9A" // U+E29A
#define ICON_FILM                    "\xEE\x83\x90" // U+E0D0
#define ICON_CLAPPERBOARD            "\xEE\x8A\x9B" // U+E29B
#define ICON_HOUSE                   "\xEE\x83\xB5" // U+E0F5
#define ICON_GLOBE                   "\xEE\x83\xA8" // U+E0E8
#define ICON_MOUNTAIN_SNOW           "\xEE\x88\xB2" // U+E232
#define ICON_PLUS                    "\xEE\x84\xBD" // U+E13D
#define ICON_MINUS                   "\xEE\x84\x9C" // U+E11C
#define ICON_CHEVRON_DOWN            "\xEE\x81\xAD" // U+E06D
#define ICON_CHEVRON_RIGHT           "\xEE\x81\xAF" // U+E06F
#define ICON_CHEVRON_UP              "\xEE\x81\xB0" // U+E070
#define ICON_LIST_CHECKS             "\xEE\x87\x90" // U+E1D0
#define ICON_INFO                    "\xEE\x83\xB9" // U+E0F9
#define ICON_TRIANGLE_ALERT          "\xEE\x86\x93" // U+E193
#define ICON_CIRCLE_HELP             "\xEE\x82\x82" // U+E082
#define ICON_MOUSE_POINTER_2         "\xEE\x87\x83" // U+E1C3
#define ICON_HAND                    "\xEE\x87\x97" // U+E1D7
#define ICON_ORBIT                   "\xEE\x8F\xA7" // U+E3E7
#define ICON_REFRESH_CW              "\xEE\x85\x85" // U+E145
#define ICON_WAND_SPARKLES           "\xEE\x8D\x97" // U+E357
#define ICON_GAUGE                   "\xEE\x86\xBF" // U+E1BF
#define ICON_CPU                     "\xEE\x82\xA9" // U+E0A9
#define ICON_MONITOR                 "\xEE\x84\x9D" // U+E11D
#define ICON_TIMER                   "\xEE\x87\xA0" // U+E1E0
#define ICON_GRID_3X3                "\xEE\x83\xA9" // U+E0E9
#define ICON_CUBOID                  "\xEE\x94\xA4" // U+E524
#define ICON_SHAPES                  "\xEE\x92\xB3" // U+E4B3
#define ICON_DROPLET                 "\xEE\x82\xB4" // U+E0B4
#define ICON_GEM                     "\xEE\x89\x82" // U+E242
#define ICON_PAINTBRUSH              "\xEE\x8B\xA7" // U+E2E7
#define ICON_BLEND                   "\xEE\x96\x9C" // U+E59C
#define ICON_SWATCH_BOOK             "\xEE\x96\x9F" // U+E59F
#define ICON_CONTRAST                "\xEE\x82\x9D" // U+E09D
#define ICON_SUN_MEDIUM              "\xEE\x8A\xB1" // U+E2B1
#define ICON_LAMP_DESK               "\xEE\x8B\x9A" // U+E2DA
#define ICON_LAMP_CEILING            "\xEE\x8B\x99" // U+E2D9
#define ICON_FLASHLIGHT              "\xEE\x83\x93" // U+E0D3
#define ICON_CROSSHAIR               "\xEE\x82\xAC" // U+E0AC
#define ICON_VIDEO                   "\xEE\x86\xA5" // U+E1A5
#define ICON_RATIO                   "\xEE\x93\xA8" // U+E4E8
#define ICON_FRAME                   "\xEE\x8A\x91" // U+E291
#define ICON_EXPAND                  "\xEE\x88\x9A" // U+E21A
#define ICON_PANEL_LEFT              "\xEE\x84\xAA" // U+E12A
#define ICON_PANEL_RIGHT             "\xEE\x90\xB1" // U+E431
#define ICON_COMMAND                 "\xEE\x82\x9A" // U+E09A
#define ICON_KEYBOARD                "\xEE\x8A\x84" // U+E284
#define ICON_FILE_IMAGE              "\xEE\x8C\x9C" // U+E31C
#define ICON_FILE_PLUS               "\xEE\x83\x89" // U+E0C9
#define ICON_EXTERNAL_LINK           "\xEE\x82\xB9" // U+E0B9
#define ICON_CIRCLE_DOT              "\xEE\x8D\x85" // U+E345
#define ICON_TARGET                  "\xEE\x86\x80" // U+E180
#define ICON_SCAN_EYE                "\xEE\x94\xB6" // U+E536
#define ICON_IMAGE_DOWN              "\xEE\x94\xBC" // U+E53C
#define ICON_IMAGE_PLUS              "\xEE\x87\xB7" // U+E1F7
#define ICON_TAG                     "\xEE\x85\xBF" // U+E17F
#define ICON_LIST_TREE               "\xEE\x90\x88" // U+E408
#define ICON_GROUP                   "\xEE\x91\xA4" // U+E464
#define ICON_COMPONENT               "\xEE\x8A\xAD" // U+E2AD
#define ICON_CYLINDER                "\xEE\x94\xA5" // U+E525
#define ICON_SQUARE_DASHED           "\xEE\x87\x8B" // U+E1CB
#define ICON_UNGROUP                 "\xEE\x91\xA7" // U+E467
#define ICON_MAGNET                  "\xEE\x8A\xB5" // U+E2B5
#define ICON_PENCIL                  "\xEE\x87\xB9" // U+E1F9
#define ICON_EARTH                   "\xEE\x87\xB3" // U+E1F3
#define ICON_LOCATE_FIXED            "\xEE\x87\x9B" // U+E1DB
#define ICON_FOLDER_INPUT            "\xEE\x8C\xB4" // U+E334
#define ICON_LIST_FILTER             "\xEE\x91\xA0" // U+E460
#define ICON_SCAN                    "\xEE\x89\x97" // U+E257
#define ICON_CONE                    "\xEE\x94\xA3" // U+E523
#define ICON_TORUS                   "\xEE\x94\xAF" // U+E52F
#define ICON_CIRCLE                  "\xEE\x81\xB6" // U+E076
#define ICON_SHELL                   "\xEE\x93\xB7" // U+E4F7
#define ICON_VECTOR_SQUARE           "\xEE\x99\xBC" // U+E67C
#define ICON_CLOUD                   "\xEE\x82\x88" // U+E088
#define ICON_FLAME                   "\xEE\x83\x92" // U+E0D2

// Font yüklerken ikon aralığı (1.92 dinamik yükler; yine de birleşim sınırı için).
#define ICON_MIN_LUCIDE 0xE000
#define ICON_MAX_LUCIDE 0xF8FF
