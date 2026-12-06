#---------------------------------------------------------------------------------
# Oxygen. Builds oxygen.gba with devkitARM-style rules.
#---------------------------------------------------------------------------------
.SUFFIXES:
ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif
include $(DEVKITARM)/gba_rules

TARGET		:= oxygen
BUILD		:= build
SOURCES		:= source source/fatfs
INCLUDES	:= source
GAME_TITLE	:= AIRMENU
GAME_CODE	:= AIRL
MAKER_CODE	:= 00

ARCH	:= -mthumb -mthumb-interwork
CFLAGS	:= -g -Wall -O2 -mcpu=arm7tdmi -mtune=arm7tdmi $(ARCH) $(INCLUDE)
ASFLAGS	:= -g $(ARCH)
LDFLAGS	= -g $(ARCH) -Wl,-Map,$(notdir $*.map)
LIBS	:= -lgba
LIBDIRS	:= $(LIBGBA)

ifneq ($(BUILD),$(notdir $(CURDIR)))
export OUTPUT	:= $(CURDIR)/$(TARGET)
export VPATH	:= $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR	:= $(CURDIR)/$(BUILD)
CFILES		:= $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
SFILES		:= $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
export LD	:= $(CC)
export OFILES	:= $(CFILES:.c=.o) $(SFILES:.s=.o)
export INCLUDE	:= $(foreach dir,$(INCLUDES),-iquote $(CURDIR)/$(dir)) $(foreach dir,$(LIBDIRS),-I$(dir)/include) -I$(CURDIR)/$(BUILD)
export LIBPATHS	:= $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
.PHONY: $(BUILD) clean assets
all: $(BUILD)
assets:
	python3 tools/build_assets.py
$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile
clean:
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).gba
else
$(OUTPUT).gba : $(OUTPUT).elf
$(OUTPUT).elf : $(OFILES)
-include $(DEPSDIR)/*.d
endif
