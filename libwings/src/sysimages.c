/*
 * sysimages.c -- built-in images of the toolkit
 *
 * The small widget pixmaps come from WINGs/widgets.c of Window Maker; they
 * use a 4 color code rendered with the screen colors:
 *   ' ' 'w' white   '.' 'l' gray   '%' 'd' dark gray   '#' 'b' black
 *   '=' transparent (gray where the pixmap is not masked)
 * data/Images.xpm (file panel and color panel icons) and
 * data/defaultIcon.xpm are the original WINGs resources, compiled in.
 *
 * Copyright (c) 1997-2003 Alfredo K. Kojima
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sysimages.h"

#define CHECK_BUTTON_ON_WIDTH 	16
#define CHECK_BUTTON_ON_HEIGHT 	16

static const char *const CHECK_BUTTON_ON[] = {
	"               %",
	" .............%#",
	" ........... .%#",
	" .......... #.%#",
	" ......... #%.%#",
	" ........ #%..%#",
	" ... #.. #%...%#",
	" ... #% #%....%#",
	" ... % #%.....%#",
	" ...  #%......%#",
	" ... #%.......%#",
	" ...#%........%#",
	" .............%#",
	" .............%#",
	" %%%%%%%%%%%%%%#",
	"%###############"
};

#define CHECK_BUTTON_OFF_WIDTH 	16
#define CHECK_BUTTON_OFF_HEIGHT	16

static const char *const CHECK_BUTTON_OFF[] = {
	"               %",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" .............%#",
	" %%%%%%%%%%%%%%#",
	"%###############"
};

#define RADIO_BUTTON_ON_WIDTH 	15
#define RADIO_BUTTON_ON_HEIGHT	15
static const char *const RADIO_BUTTON_ON[] = {
	".....%%%%%.....",
	"...%%#####%%...",
	"..%##.....%.%..",
	".%#%..    .....",
	".%#.        ...",
	"%#..        .. ",
	"%#.          . ",
	"%#.          . ",
	"%#.          . ",
	"%#.          . ",
	".%%.        . .",
	".%..        . .",
	"..%...    .. ..",
	".... .....  ...",
	".....     .....",
};

#define RADIO_BUTTON_OFF_WIDTH 	15
#define RADIO_BUTTON_OFF_HEIGHT	15
static const char *const RADIO_BUTTON_OFF[] = {
	".....%%%%%.....",
	"...%%#####%%...",
	"..%##.......%..",
	".%#%...........",
	".%#............",
	"%#............ ",
	"%#............ ",
	"%#............ ",
	"%#............ ",
	"%#............ ",
	".%%.......... .",
	".%........... .",
	"..%......... ..",
	".... .....  ...",
	".....     .....",
};

#define TRISTATE_BUTTON_ON_WIDTH 	15
#define TRISTATE_BUTTON_ON_HEIGHT	15
static const char *const TRISTATE_BUTTON_ON[] = {
	"%%%%%%%%%%%%%%.",
	"%%%%%%%%%%%%%. ",
	"%%           . ",
	"%% ##     ## . ",
	"%% ###   ### . ",
	"%%  ### ###  . ",
	"%%   #####   . ",
	"%%    ###    . ",
	"%%   #####   . ",
	"%%  ### ###  . ",
	"%% ###   ### . ",
	"%% ##     ## . ",
	"%%           . ",
	"%............. ",
	".              ",
};

#define TRISTATE_BUTTON_OFF_WIDTH 	15
#define TRISTATE_BUTTON_OFF_HEIGHT	15
static const char *const TRISTATE_BUTTON_OFF[] = {
	"%%%%%%%%%%%%%%.",
	"%%%%%%%%%%%%%. ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%%           . ",
	"%............. ",
	".              ",
};

#define TRISTATE_BUTTON_TRI_WIDTH 	15
#define TRISTATE_BUTTON_TRI_HEIGHT	15
static const char *const TRISTATE_BUTTON_TRI[] = {
	"%%%%%%%%%%%%%%.",
	"%%%%%%%%%%%%%. ",
	"%%           . ",
	"%% # # # # # . ",
	"%%  # # # #  . ",
	"%% # # # # # . ",
	"%%  # # # #  . ",
	"%% # # # # # . ",
	"%%  # # # #  . ",
	"%% # # # # # . ",
	"%%  # # # #  . ",
	"%% # # # # # . ",
	"%%           . ",
	"%............. ",
	".              ",
};

static const char *const BUTTON_ARROW[] = {
	"..................",
	"....##....#### ...",
	"...#.%....#... ...",
	"..#..%#####... ...",
	".#............ ...",
	"#............. ...",
	".#............ ...",
	"..#..          ...",
	"...#. ............",
	"....# ............"
};

#define BUTTON_ARROW_WIDTH	18
#define BUTTON_ARROW_HEIGHT	10

static const char *const BUTTON_ARROW2[] = {
	"                  ",
	"    ##    ####.   ",
	"   # %    #   .   ",
	"  #  %#####   .   ",
	" #            .   ",
	"#             .   ",
	" #            .   ",
	"  #  ..........   ",
	"   # .            ",
	"    #.            "
};

#define BUTTON_ARROW2_WIDTH	18
#define BUTTON_ARROW2_HEIGHT	10

static const char *const SCROLLER_DIMPLE[] = {
	".%###.",
	"%#%%%%",
	"#%%...",
	"#%..  ",
	"#%.   ",
	".%.  ."
};

#define SCROLLER_DIMPLE_WIDTH   6
#define SCROLLER_DIMPLE_HEIGHT  6

static const char *const SCROLLER_ARROW_UP[] = {
	"....%....",
	"....#....",
	"...%#%...",
	"...###...",
	"..%###%..",
	"..#####..",
	".%#####%.",
	".#######.",
	"%#######%"
};

static const char *const HI_SCROLLER_ARROW_UP[] = {
	"    %    ",
	"    %    ",
	"   %%%   ",
	"   %%%   ",
	"  %%%%%  ",
	"  %%%%%  ",
	" %%%%%%% ",
	" %%%%%%% ",
	"%%%%%%%%%"
};

#define SCROLLER_ARROW_UP_WIDTH   9
#define SCROLLER_ARROW_UP_HEIGHT  9

static const char *const SCROLLER_ARROW_DOWN[] = {
	"%#######%",
	".#######.",
	".%#####%.",
	"..#####..",
	"..%###%..",
	"...###...",
	"...%#%...",
	"....#....",
	"....%...."
};

static const char *const HI_SCROLLER_ARROW_DOWN[] = {
	"%%%%%%%%%",
	" %%%%%%% ",
	" %%%%%%% ",
	"  %%%%%  ",
	"  %%%%%  ",
	"   %%%   ",
	"   %%%   ",
	"    %    ",
	"    %    "
};

#define SCROLLER_ARROW_DOWN_WIDTH   9
#define SCROLLER_ARROW_DOWN_HEIGHT  9

static const char *const SCROLLER_ARROW_LEFT[] = {
	"........%",
	"......%##",
	"....%####",
	"..%######",
	"%########",
	"..%######",
	"....%####",
	"......%##",
	"........%"
};

static const char *const HI_SCROLLER_ARROW_LEFT[] = {
	"        %",
	"      %%%",
	"    %%%%%",
	"  %%%%%%%",
	"%%%%%%%%%",
	"  %%%%%%%",
	"    %%%%%",
	"      %%%",
	"        %"
};

#define SCROLLER_ARROW_LEFT_WIDTH   9
#define SCROLLER_ARROW_LEFT_HEIGHT  9

static const char *const SCROLLER_ARROW_RIGHT[] = {
	"%........",
	"##%......",
	"####%....",
	"######%..",
	"########%",
	"######%..",
	"####%....",
	"##%......",
	"%........"
};

static const char *const HI_SCROLLER_ARROW_RIGHT[] = {
	"%        ",
	"%%%      ",
	"%%%%%    ",
	"%%%%%%%  ",
	"%%%%%%%%%",
	"%%%%%%%  ",
	"%%%%%    ",
	"%%%      ",
	"%        "
};

#define SCROLLER_ARROW_RIGHT_WIDTH   9
#define SCROLLER_ARROW_RIGHT_HEIGHT  9

static const char *const POPUP_INDICATOR[] = {
	"        #==",
	" ......%#==",
	" ......%#%%",
	" ......%#%%",
	" %%%%%%%#%%",
	"#########%%",
	"==%%%%%%%%%",
	"==%%%%%%%%%"
};

#define POPUP_INDICATOR_WIDTH	11
#define POPUP_INDICATOR_HEIGHT 	8

static const char *const PULLDOWN_INDICATOR[] = {
	"=#######=",
	"=%===== =",
	"==%=== ==",
	"==%=== ==",
	"===%= ===",
	"===%= ===",
	"====%===="
};

#define PULLDOWN_INDICATOR_WIDTH	9
#define PULLDOWN_INDICATOR_HEIGHT 	7

#define CHECK_MARK_WIDTH 	8
#define CHECK_MARK_HEIGHT 	10

static const char *const CHECK_MARK[] = {
	"======== ",
	"======= #",
	"====== #%",
	"===== #%=",
	" #== #%==",
	" #% #%===",
	" % #%====",
	"  #%=====",
	" #%======",
	"#%======="
};


/* the sliding switch (WBTSlideSwitch): the pill, its knob at the left (off) or at the right (on) */
#define SLIDE_SWITCH_WIDTH 	30
#define SLIDE_SWITCH_HEIGHT 	16

static const char *const SLIDE_SWITCH_OFF[] = {
	"==============================",
	"=====####################=====",
	"====######..............##====",
	"===###    ##..............#===",
	"==##        #..............#==",
	"=###        #..............##=",
	"=##          #..............#=",
	"=##          #..............#=",
	"=##          #..............#=",
	"=##          #..............#=",
	"=###        #..............##=",
	"==##        #..............#==",
	"===###    ##..............#===",
	"====######..............##====",
	"=====####################=====",
	"=============================="
};

static const char *const SLIDE_SWITCH_ON[] = {
	"==============================",
	"=====%%%%%%%%%%%%%%%%%%%%=====",
	"====%%%%%%%%%%%%%%%%%%%%%%====",
	"===%%%%%%%%%%%%%%%%%    %%%===",
	"==%%%%%%%%%%%%%%%%        %%==",
	"=%%%%%%%%%%%%%%%%%        %%%=",
	"=%%%%%%%%%%%%%%%%          %%=",
	"=%%%%%%%%%%%%%%%%          %%=",
	"=%%%%%%%%%%%%%%%%          %%=",
	"=%%%%%%%%%%%%%%%%          %%=",
	"=%%%%%%%%%%%%%%%%%        %%%=",
	"==%%%%%%%%%%%%%%%%        %%==",
	"===%%%%%%%%%%%%%%%%%    %%%===",
	"====%%%%%%%%%%%%%%%%%%%%%%====",
	"=====%%%%%%%%%%%%%%%%%%%%=====",
	"=============================="
};

#include "../data/Images.xpm"
#include "../data/defaultIcon.xpm"

#define IMG(name, w, h, masked) { name, w, h, masked }

const W_SysImage W_SysImages[W_SYSIMG_COUNT] = {
	IMG(CHECK_BUTTON_ON, CHECK_BUTTON_ON_WIDTH, CHECK_BUTTON_ON_HEIGHT, 0),
	IMG(CHECK_BUTTON_OFF, CHECK_BUTTON_OFF_WIDTH, CHECK_BUTTON_OFF_HEIGHT, 0),
	IMG(RADIO_BUTTON_ON, RADIO_BUTTON_ON_WIDTH, RADIO_BUTTON_ON_HEIGHT, 0),
	IMG(RADIO_BUTTON_OFF, RADIO_BUTTON_OFF_WIDTH, RADIO_BUTTON_OFF_HEIGHT, 0),
	IMG(TRISTATE_BUTTON_ON, TRISTATE_BUTTON_ON_WIDTH, TRISTATE_BUTTON_ON_HEIGHT, 0),
	IMG(TRISTATE_BUTTON_OFF, TRISTATE_BUTTON_OFF_WIDTH, TRISTATE_BUTTON_OFF_HEIGHT, 0),
	IMG(TRISTATE_BUTTON_TRI, TRISTATE_BUTTON_TRI_WIDTH, TRISTATE_BUTTON_TRI_HEIGHT, 0),
	IMG(BUTTON_ARROW, BUTTON_ARROW_WIDTH, BUTTON_ARROW_HEIGHT, 0),
	IMG(BUTTON_ARROW2, BUTTON_ARROW2_WIDTH, BUTTON_ARROW2_HEIGHT, 0),
	IMG(SCROLLER_DIMPLE, SCROLLER_DIMPLE_WIDTH, SCROLLER_DIMPLE_HEIGHT, 0),
	IMG(SCROLLER_ARROW_UP, SCROLLER_ARROW_UP_WIDTH, SCROLLER_ARROW_UP_HEIGHT, 1),
	IMG(HI_SCROLLER_ARROW_UP, SCROLLER_ARROW_UP_WIDTH, SCROLLER_ARROW_UP_HEIGHT, 1),
	IMG(SCROLLER_ARROW_DOWN, SCROLLER_ARROW_DOWN_WIDTH, SCROLLER_ARROW_DOWN_HEIGHT, 1),
	IMG(HI_SCROLLER_ARROW_DOWN, SCROLLER_ARROW_DOWN_WIDTH, SCROLLER_ARROW_DOWN_HEIGHT, 1),
	IMG(SCROLLER_ARROW_LEFT, SCROLLER_ARROW_LEFT_WIDTH, SCROLLER_ARROW_LEFT_HEIGHT, 1),
	IMG(HI_SCROLLER_ARROW_LEFT, SCROLLER_ARROW_LEFT_WIDTH, SCROLLER_ARROW_LEFT_HEIGHT, 1),
	IMG(SCROLLER_ARROW_RIGHT, SCROLLER_ARROW_RIGHT_WIDTH, SCROLLER_ARROW_RIGHT_HEIGHT, 1),
	IMG(HI_SCROLLER_ARROW_RIGHT, SCROLLER_ARROW_RIGHT_WIDTH, SCROLLER_ARROW_RIGHT_HEIGHT, 1),
	IMG(POPUP_INDICATOR, POPUP_INDICATOR_WIDTH, POPUP_INDICATOR_HEIGHT, 1),
	IMG(PULLDOWN_INDICATOR, PULLDOWN_INDICATOR_WIDTH, PULLDOWN_INDICATOR_HEIGHT, 1),
	IMG(CHECK_MARK, CHECK_MARK_WIDTH, CHECK_MARK_HEIGHT, 1),
	IMG(SLIDE_SWITCH_OFF, SLIDE_SWITCH_WIDTH, SLIDE_SWITCH_HEIGHT, 1),
	IMG(SLIDE_SWITCH_ON, SLIDE_SWITCH_WIDTH, SLIDE_SWITCH_HEIGHT, 1),
	IMG(SLIDE_SWITCH_OFF, SLIDE_SWITCH_WIDTH, SLIDE_SWITCH_HEIGHT, 1),
	IMG(SLIDE_SWITCH_ON, SLIDE_SWITCH_WIDTH, SLIDE_SWITCH_HEIGHT, 1)
};

char **W_ImagesXPM(void)
{
	return Images_xpm;
}

char **W_DefaultIconXPM(void)
{
	return defaultIcon_xpm;
}
