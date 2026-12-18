# Co-op with dosbox3d's WC1 multiplayer for wc1-re's SDL2 port, as wc1-re's
# Makefile includes it with WC1_MP set to this directory and MODERN_NET=1: the
# session and its messages, the rooms' libraries, and their checks. The
# Makefile links MODERN_NET_OBJS, MODERN_NANOPB_OBJS and MODERN_NET_LIBS into
# the game. wc2-re's Makefile includes it with WC_MP_GAME=wc2 as well, for
# Wing Commander II's session (wc2/) on the same transport and rooms.
WC_MP_GAME ?= wc1

# The session, its messages (nanopb encodes them) and the launcher's options.
ifeq ($(WC_MP_GAME),wc2)
MODERN_NET_SRCS = \
	$(WC1_MP)/wc2/chat.c \
	$(WC1_MP)/wc2/hooks.c \
	$(WC1_MP)/net/launch.c \
	$(WC1_MP)/net/link.c \
	$(WC1_MP)/net/lobby.c \
	$(WC1_MP)/wc2/replay.c \
	$(WC1_MP)/wc2/session.c \
	$(WC1_MP)/net/transport.c \
	$(WC1_MP)/wc2/wc2.pb.c \
	$(WC1_MP)/wc2/wire.c
else
MODERN_NET_SRCS = \
	$(WC1_MP)/net/chat.c \
	$(WC1_MP)/net/hooks.c \
	$(WC1_MP)/net/launch.c \
	$(WC1_MP)/net/link.c \
	$(WC1_MP)/net/lobby.c \
	$(WC1_MP)/net/replay.c \
	$(WC1_MP)/net/session.c \
	$(WC1_MP)/net/transport.c \
	$(WC1_MP)/net/wc1.pb.c \
	$(WC1_MP)/net/wire.c
endif
MODERN_NANOPB_SRCS = \
	$(WC1_MP)/third_party/nanopb/pb_common.c \
	$(WC1_MP)/third_party/nanopb/pb_decode.c \
	$(WC1_MP)/third_party/nanopb/pb_encode.c
# In the browser (MODERN_WEB=1, wc1-re's make modern-web) the page (web/page,
# dosbox3d's) is the lobby: the game only joins its room (web/lobby.c).
ifeq ($(MODERN_WEB),1)
MODERN_NET_SRCS := $(filter-out $(WC1_MP)/net/lobby.c,$(MODERN_NET_SRCS)) $(WC1_MP)/web/lobby.c
endif
MODERN_NET_OBJS = $(patsubst $(WC1_MP)/%.c,$(MODERN_OUT_DIR)/obj/mp/%.o,$(MODERN_NET_SRCS))
MODERN_NANOPB_OBJS = $(patsubst $(WC1_MP)/%.c,$(MODERN_OUT_DIR)/obj/mp/%.o,$(MODERN_NANOPB_SRCS))
# wc1-re declares what these define in its src/port/net/net.h and launch.h;
# their includes of the files here find them on this path.
MODERN_CPPFLAGS += -I$(WC1_MP)
MODERN_GUI_SRCS += $(wildcard $(WC1_MP)/launcher/*)
ifneq (,$(filter MINGW% MSYS% CYGWIN%,$(UNAME_S)))
MODERN_PLATFORM_LIBS += -lws2_32
endif

NANOPB_CPPFLAGS = -I$(WC1_MP)/third_party/nanopb -DPB_ENABLE_MALLOC=1
$(MODERN_NET_OBJS): MODERN_CPPFLAGS += $(NANOPB_CPPFLAGS)
# The shared files (net/) take WC2's messages and its names on the pages.
ifeq ($(WC_MP_GAME),wc2)
$(MODERN_NET_OBJS): MODERN_CPPFLAGS += -DNET_MESSAGES_H='"wc2/wc2.pb.h"' \
	-DNET_LOBBY_NAMES_H='"wc2/lobby_names.h"'
endif
# The fuzzer's way into the session (tests/net_fuzz.c).
ifeq ($(MODERN_FUZZING),1)
$(MODERN_NET_OBJS): MODERN_CPPFLAGS += -DSDL_NET_TESTING=1
endif

$(MODERN_NET_OBJS): $(MODERN_OUT_DIR)/obj/mp/%.o: $(WC1_MP)/%.c | modern-check-deps
	@mkdir -p $(dir $@)
	$(MODERN_CC) $(MODERN_CPPFLAGS) $(MODERN_CFLAGS) \
		$(MODERN_SECTION_FLAGS) $(MODERN_SANITIZER_FLAGS) \
		$(MODERN_DEPFLAGS) -c $< -o $@

$(MODERN_NANOPB_OBJS): $(MODERN_OUT_DIR)/obj/mp/%.o: $(WC1_MP)/%.c | modern-check-deps
	@mkdir -p $(dir $@)
	$(MODERN_CC) $(NANOPB_CPPFLAGS) $(MODERN_CFLAGS) \
		$(MODERN_SECTION_FLAGS) $(MODERN_SANITIZER_FLAGS) \
		$(MODERN_DEPFLAGS) -c $< -o $@

# nanopb is a submodule.
$(MODERN_NANOPB_SRCS):
	@echo "$(WC1_MP)/third_party/nanopb is empty; run 'git submodule update --init --recursive'." >&2
	@exit 1

# Rooms (lobbylink's WebRTC rooms, the browser's only way to play) link
# wclobby, C++ on lobbylink's C++ client, libdatachannel and Mbed TLS
# ($(WC1_MP)/wclobby), which CMake builds; they are in every build where
# CMake is. MODERN_LOBBY=0 leaves them out.
MODERN_LOBBY ?= $(if $(shell command -v $(MODERN_CMAKE) 2>/dev/null),1,0)
WCLOBBY_DIR = $(WC1_MP)/wclobby
WCLOBBY_TARGET_DIR = $(MODERN_OUT_DIR)/wclobby
# Touched when CMake rebuilds any of the libraries.
WCLOBBY_STAMP = $(WCLOBBY_TARGET_DIR)/libraries.stamp
# The submodules it builds them from.
WCLOBBY_SUBMODULES = $(WC1_MP)/third_party/lobbylink $(WC1_MP)/third_party/libdatachannel/deps/libjuice \
	$(WC1_MP)/third_party/libdatachannel/deps/usrsctp $(WC1_MP)/third_party/libdatachannel/deps/plog \
	$(WC1_MP)/third_party/mbedtls $(WC1_MP)/third_party/utf8proc $(WC1_MP)/third_party/certifi
# The static libraries in link order, and what they need from the system.
WCLOBBY_LINK = $(WCLOBBY_TARGET_DIR)/link-flags
MODERN_NET_LOBBY_FLAG = $(MODERN_OUT_DIR)/net-lobby.flag
ifeq ($(MODERN_WEB),1)
# The browser's rooms are web/wclobby.js, dosbox3d's wclobby on the page's
# lobbylink client (Module.P2PGame), which takes the page's own connection.
MODERN_LOBBY = 1
MODERN_NET_LIBS = --js-library $(WC1_MP)/web/wclobby.js
MODERN_NET_LOBBY_OBJS = $(addprefix $(MODERN_OUT_DIR)/obj/mp/,net/transport.o web/lobby.o)
$(MODERN_NET_LOBBY_OBJS): MODERN_CPPFLAGS += -DSDL_NET_LOBBY=1 -I$(WC1_MP)/wclobby/include
else ifeq ($(MODERN_LOBBY),1)
MODERN_NET_LIBS = $$(cat $(WCLOBBY_LINK))
MODERN_GUI_NET_LIBS = $$(tr ' ' ';' < $(WCLOBBY_LINK))
MODERN_NET_LOBBY_OBJS = $(addprefix $(MODERN_OUT_DIR)/obj/mp/net/,transport.o lobby.o)
$(MODERN_NET_LOBBY_OBJS): MODERN_CPPFLAGS += -DSDL_NET_LOBBY=1 -I$(WC1_MP)/wclobby/include
$(MODERN_NET_LOBBY_OBJS): $(WCLOBBY_STAMP)
endif
$(addprefix $(MODERN_OUT_DIR)/obj/mp/net/,transport.o lobby.o): $(MODERN_NET_LOBBY_FLAG)

# Rebuild the transport when MODERN_LOBBY changes.
$(MODERN_NET_LOBBY_FLAG): FORCE
	@mkdir -p $(dir $@)
	@echo $(MODERN_LOBBY) | cmp -s - $@ || echo $(MODERN_LOBBY) > $@

# CMake works out what to rebuild, so ask it every time.
$(WCLOBBY_STAMP): FORCE
	@command -v $(MODERN_CMAKE) >/dev/null 2>&1 || { \
		echo "MODERN_LOBBY=1 needs CMake to build wclobby." >&2; \
		exit 1; \
	}
	@for d in $(WCLOBBY_SUBMODULES); do \
		test -n "$$(ls -A $$d 2>/dev/null)" || { \
			echo "$$d is empty; run 'git submodule update --init --recursive'." >&2; \
			exit 1; \
		}; \
	done
	@test -f $(WCLOBBY_TARGET_DIR)/CMakeCache.txt || { \
		echo "Configuring wclobby in $(WCLOBBY_TARGET_DIR)"; \
		mkdir -p $(WCLOBBY_TARGET_DIR) && \
		$(MODERN_CMAKE) -S $(WCLOBBY_DIR) -B $(WCLOBBY_TARGET_DIR) -DCMAKE_BUILD_TYPE=Release \
			-DCMAKE_C_COMPILER="$(MODERN_CC)" -DCMAKE_CXX_COMPILER="$(MODERN_CXX)" \
			> $(WCLOBBY_TARGET_DIR)/cmake.log || { cat $(WCLOBBY_TARGET_DIR)/cmake.log >&2; exit 1; }; \
	}
	$(MODERN_CMAKE) --build $(WCLOBBY_TARGET_DIR) --target wclobby-all

.PHONY: FORCE
FORCE:

# The network messages: net/wc1.proto comes from dosbox3d through
# bin/sync-wcnet.py, and nanopb_generator (pip install nanopb) makes the C.
NANOPB_GENERATOR ?= nanopb_generator
.PHONY: net-proto check-net
net-proto:
	cd $(WC1_MP)/net && $(NANOPB_GENERATOR) -f wc1.options wc1.proto
	cd $(WC1_MP)/wc2 && $(NANOPB_GENERATOR) -f wc2.options wc2.proto

# The codec check is the game's: WC1's messages (net/wc1.proto) against
# tests/wc1_vectors.h, or with WC_MP_GAME=wc2 Wing Commander II's
# (wc2/wc2.proto) against tests/wc2_vectors.h.
ifeq ($(WC_MP_GAME),wc2)
NET_CODEC_PROTO = $(WC1_MP)/wc2/wc2
NET_CODEC_VECTORS = $(WC1_MP)/tests/wc2_vectors.h
NET_CODEC_FLAGS = -DNET_CODEC_WC2
else
NET_CODEC_PROTO = $(WC1_MP)/net/wc1
NET_CODEC_VECTORS = $(WC1_MP)/tests/wc1_vectors.h
NET_CODEC_FLAGS =
endif
NET_CODEC_TEST = $(MODERN_OUT_DIR)/net-codec-test$(MODERN_EXE_SUFFIX)
$(NET_CODEC_TEST): $(WC1_MP)/tests/codec_test.c $(NET_CODEC_VECTORS) \
		$(NET_CODEC_PROTO).pb.c $(NET_CODEC_PROTO).pb.h $(MODERN_NANOPB_SRCS) $(WC1_MP)/port.mk
	@mkdir -p $(dir $@)
	$(MODERN_CC) -std=c11 -Wall -Wextra $(NANOPB_CPPFLAGS) -I$(WC1_MP) $(NET_CODEC_FLAGS) \
		$(MODERN_SANITIZER_FLAGS) $(WC1_MP)/tests/codec_test.c \
		$(NET_CODEC_PROTO).pb.c $(MODERN_NANOPB_SRCS) -o $@

check-net: $(NET_CODEC_TEST)
	$(NET_CODEC_TEST)
ifeq ($(MODERN_LOBBY),1)
# The public lobby's chat rules.
.PHONY: check-net-chat
check-net: check-net-chat
check-net-chat: $(WCLOBBY_STAMP)
	$(MODERN_CMAKE) --build $(WCLOBBY_TARGET_DIR) --target chatfilter-test
	$(WCLOBBY_TARGET_DIR)/chatfilter-test$(MODERN_EXE_SUFFIX)
endif
