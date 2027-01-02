#ifndef CIEL_FILE_ICONS_H
#define CIEL_FILE_ICONS_H

/* Shared file presentation for the desktop and file browsers. */
static const struct {
    const char *suffix, *icon, *type;
} ciel_file_icons[] = {
    {".txt", "text", "Text file"}, {".md", "text", "Markdown"},
    {".sh", "terminal", "Shell script"}, {".shrc", "settings", "Shell config"},
    {".shlog", "text", "Shell history"},
    {".log", "text", "Log file"}, {".ini", "settings", "INI config"},
    {".conf", "settings", "Config"}, {".c", "text", "C source"},
    {".h", "text", "C header"}, {".pdf", "file", "PDF document"},
    {".docx", "text", "Word document"}, {".odt", "text", "OpenDocument text"},
    {".bmp", "image_file", "BMP image"}, {".png", "image_file", "PNG image"},
    {".jpg", "image_file", "JPEG image"}, {".jpeg", "image_file", "JPEG image"},
    {".webp", "image_file", "WebP image"}, {".wav", "audio_file", "WAV audio"},
    {".mp3", "audio_file", "MP3 audio"}, {".flac", "audio_file", "FLAC audio"},
    {".ogg", "audio_file", "Ogg audio"}, {".elf", "app", "Program"},
    {".so", "chip", "Library"}, {".so.1", "chip", "Library"},
    {".iso", "disk", "ISO image"}, {".img", "drive", "Disk image"},
    {".zip", "file", "ZIP archive"}, {".tar", "file", "TAR archive"},
    {".ttf", "text", "TrueType font"}, {".otf", "text", "OpenType font"},
    {".psf", "text", "PSF bitmap font"}, {".psfu", "text", "PSF bitmap font"}
};

/* Horizontal runs of a 7x7 northeast arrow, inside a contrasting tile. */
static const unsigned char ciel_link_arrow[7][2] = {
    {2, 5}, {4, 3}, {3, 4}, {2, 2}, {1, 2}, {0, 2}, {0, 1}
};

#endif
