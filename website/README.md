# CineLens website

A React (Vite) landing page. All the text is in `src/content.js`; the layout is in `src/App.jsx` and the look in `src/styles.css`.

```
npm install        # once
npm run dev        # live preview while editing
npm run build      # writes the finished site to dist/
```

Upload the contents of `dist/` to any static host. Screenshots live in `public/shots/` and were taken from the real app
(`CineLens.exe --screenshot ...`, `--screenshot-export-dialog ...`) with the Blender open movies Sintel, Big Buck Bunny and
Tears of Steel (CC BY 3.0, credited in the footer). Retake them when the interface changes.

Every claim on the page should be backed by `docs/FEATURES.md` or `docs/STATUS.md`. When a feature ships, add it to
`src/content.js`; when the first public build exists, replace the disabled button in the "Get CineLens" section.
