Fixed:
- **Optimize & Upload** repairs common malformed EPUB markup that stopped a book from indexing.
- File Transfer falls back to a regular upload when the browser refuses the WebSocket, such as behind an HTTPS proxy.
- Generated clippings and crash reports stay out of Library, Recents and next-book suggestions; **Browse Files** still shows them. The Library index rebuilds once after the update.
- An OPDS entry with its own search link opens the entry instead of the search.
- The font download list uses less memory while it loads.
- A USB serial screenshot cut short by a stalled computer is rejected instead of saved corrupted.
