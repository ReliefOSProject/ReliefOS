/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RELIEFOS_FILEMAN_ASSOCIATIONS_H
#define RELIEFOS_FILEMAN_ASSOCIATIONS_H

/** Open a document with its XDG MIME default, returning zero or negative errno. */
int fileman_mime_open(const char *path);
/** Launch an explicitly selected desktop entry or executable, or make it the MIME default. */
int fileman_mime_application(const char *path, const char *application, bool set_default);

#endif
