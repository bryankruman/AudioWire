# Narrow fixes for the pinned AOO revision. No change to the audio protocol.
function(aw_patch_aoo relative before after)
    set(path "${aoo_SOURCE_DIR}/${relative}")
    file(READ "${path}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    string(FIND "${source}" "${after}" already_patched)
    if(NOT already_patched EQUAL -1)
        return()
    endif()
    string(FIND "${source}" "${before}" original)
    if(original EQUAL -1)
        message(FATAL_ERROR "Pinned AOO compatibility context changed: ${relative}")
    endif()
    string(REPLACE "${before}" "${after}" source "${source}")
    file(WRITE "${path}" "${source}")
endfunction()

# The sink topped up its resampler using the previous clock ratio and changed the
# ratio afterwards. The smallest change could leave it one sample short, and it then
# played silence and threw away queued audio although several blocks were waiting.
aw_patch_aoo(lib/src/sink.cpp
[=[    while (audioqueue_.read_available() && infoqueue_.read_available()
           && readsamples > resampler_.read_available()]=]
[=[    // AudioWire: settle the clock ratio before deciding how much audio is needed.
    resampler_.update(samplerate_, s.real_samplerate());
    while (audioqueue_.read_available() && infoqueue_.read_available()
           && readsamples > resampler_.read_available()]=])
aw_patch_aoo(lib/src/sink.cpp
[=[    // update resampler
    resampler_.update(samplerate_, s.real_samplerate());
]=]
[=[    // AudioWire: the clock ratio was settled above.
]=])
