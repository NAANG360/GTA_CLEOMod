LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := CLEOMod
LOCAL_CPP_EXTENSION := .cpp .cc
LOCAL_SRC_FILES := main.cpp cleo_menu.cpp mission_skip.cpp mod/logger.cpp
LOCAL_C_INCLUDES += $(LOCAL_PATH)
LOCAL_CPPFLAGS += -std=c++17 -O2 -DNDEBUG -fexceptions -frtti -DAML_CLEO
LOCAL_CFLAGS += -O2 -DNDEBUG
LOCAL_LDLIBS += -llog -landroid
include $(BUILD_SHARED_LIBRARY)
