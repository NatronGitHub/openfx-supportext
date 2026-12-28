# functional_objects_definitions: the compile definitions of the object library functional_objects, as generated
# (FILE): those of functional_objects_a, which it is compiled like, including the one set after
# supportext_object_library()
file(READ "${FILE}" _defs)
if(NOT _defs MATCHES "SX_OBJECTS_LIKE=1")
  message(FATAL_ERROR "functional_objects lacks functional_objects_a's definition SX_OBJECTS_LIKE=1: '${_defs}'")
endif()
