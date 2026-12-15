#ifndef METADATA_H
#define METADATA_H

/* Archive-mode metadata preservation. POSIX ACLs are carried in Linux xattrs. */
int preserve_metadata_tree(const char *src, const char *dst);
void preserve_metadata_reset(void);

#endif
