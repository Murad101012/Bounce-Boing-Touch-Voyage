/* vita-elf-create appends import and module data to the executable segment.
   Page alignment alone can leave too little space before .init_array. */
SECTIONS { . = . + 0x2000; }
INSERT BEFORE .init_array;
