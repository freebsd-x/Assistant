# Assistant: ask Claude in plain words. Built against the FreeBSD-X SDK:
#   meson setup build && ninja -C build && ./bundle.sh
# (In the tree before the SDK is installed:
#   PKG_CONFIG_PATH=../../out/meson-uninstalled meson setup build)
project('assistant', 'cpp',
  version         : '0.1.0',
  default_options : ['cpp_std=c++23', 'warning_level=3'])

# Voice input when whisper.cpp is installed (pkg install whisper.cpp).
whisper_dep = dependency('whisper', required : get_option('voice'))
assistant_srcs = ['src/main.cc', 'src/chat.cc', 'src/chats.cc', 'src/http.cc', 'src/memory.cc', 'src/quick.cc', 'src/servers.cc', 'src/settings_panel.cc', 'src/speech.cc', 'src/store.cc', 'src/tools.cc']
assistant_args = []
if whisper_dep.found()
  assistant_srcs += 'src/voice.cc'
  assistant_args += '-DASSISTANT_VOICE'
endif

executable('assistant', assistant_srcs,
  cpp_args     : assistant_args,
  dependencies : [dependency('fbx-ui', include_type : 'system'),
                  dependency('libcurl'), dependency('threads'), whisper_dep])

test_json = executable('json_test', 'tests/json_test.cc')
test('endpoint', executable('endpoint_test', 'tests/endpoint_test.cc'))
test('json', test_json)
test('chat', executable('chat_test', 'tests/chat_test.cc', 'src/chat.cc', 'src/chats.cc', 'src/http.cc', 'src/memory.cc', 'src/quick.cc', 'src/servers.cc',
                        'src/store.cc', 'src/tools.cc',
  dependencies : [dependency('fbx-ui', include_type : 'system'), dependency('libcurl'), dependency('threads')]))
test('quick', executable('quick_test', 'tests/quick_test.cc', 'src/chat.cc', 'src/chats.cc', 'src/http.cc', 'src/memory.cc', 'src/quick.cc', 'src/servers.cc',
                         'src/store.cc', 'src/tools.cc',
  dependencies : [dependency('fbx-ui', include_type : 'system'), dependency('libcurl'), dependency('threads')]))
test('memory', executable('memory_test', 'tests/memory_test.cc', 'src/memory.cc', 'src/store.cc',
  dependencies : [dependency('fbx-ui', include_type : 'system')]))
test('speech', executable('speech_test', 'tests/speech_test.cc', 'src/speech.cc', 'src/http.cc', 'src/servers.cc', 'src/store.cc',
  dependencies : [dependency('fbx-ui', include_type : 'system'), dependency('libcurl'), dependency('threads')]))

# Needs a speech model and a recording, so it isn't run by `meson test`:
#   build/voice_test ~/.local/share/freebsdx/com.freebsdx.assistant/assistant speech.wav "words you said"
if whisper_dep.found()
  executable('voice_test', 'tests/voice_test.cc', 'src/voice.cc',
    dependencies : [dependency('fbx-ui', include_type : 'system'), whisper_dep, dependency('threads')])
endif
