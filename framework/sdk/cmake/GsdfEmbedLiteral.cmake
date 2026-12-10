# GSDF SDK: the writer of a file's bytes as C string literals, shared by GsdfEmbedUi.cmake (a web editor's folder, at
# build time) and gsdf_embed_files() (GsdfSDKHelpers.cmake, any files, at configure time). Included, never run.
#
# Every byte is a \xNN escape, cut into pieces of 3000 bytes. The size of a piece is the one thing here that is not
# free: MSVC refuses a single literal over 16380 characters (C2026), and a piece of 3000 bytes is 12000 characters
# escaped. Adjacent pieces concatenate into one array, which every compiler takes at any length.

# A C string literal for any text: every byte as \xNN, so a quote, a backslash or a byte of UTF-8 in a file name cannot
# end the literal early.
function(_gsdf_c_literal OUT TEXT)
  string(HEX "${TEXT}" _hex)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "\\\\x\\1" _esc "${_hex}")
  set(${OUT} "\"${_esc}\"" PARENT_SCOPE)
endfunction()

# The file at PATH as adjacent literal pieces, one per line, in OUT; BYTES gets its size.
function(_gsdf_file_pieces OUT BYTES PATH)
  file(READ "${PATH}" _hex HEX)
  string(LENGTH "${_hex}" _n)
  math(EXPR _bytes "${_n} / 2")
  set(_pieces "")
  set(_pos 0)
  while(_pos LESS _n)
    string(SUBSTRING "${_hex}" ${_pos} 6000 _piece)  # 6000 hex digits: 3000 bytes
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "\\\\x\\1" _piece "${_piece}")
    string(APPEND _pieces "    \"${_piece}\"\n")
    math(EXPR _pos "${_pos} + 6000")
  endwhile()
  if(_bytes EQUAL 0)
    set(_pieces "    \"\"\n")
  endif()
  set(${OUT} "${_pieces}" PARENT_SCOPE)
  set(${BYTES} ${_bytes} PARENT_SCOPE)
endfunction()
