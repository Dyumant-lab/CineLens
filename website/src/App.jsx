import {
  features,
  pipeline,
  formats,
  checks,
  measured,
  shots,
  status,
  faq,
  builtWith,
  sourceUrl,
  scanUrl,
} from './content.js'
import release from './release.json'

const links = [
  ['Features', '#features'],
  ['Export', '#export'],
  ['Verification', '#verification'],
  ['Roadmap', '#roadmap'],
  ['FAQ', '#faq'],
]

function Mark() {
  return (
    <svg className="mark" viewBox="0 0 64 64" aria-hidden="true">
      <circle cx="32" cy="32" r="22" fill="none" stroke="currentColor" strokeWidth="6" />
      <circle cx="32" cy="32" r="8" fill="currentColor" />
    </svg>
  )
}

function Notice() {
  return (
    <div className="notice">
      <div className="wrap">
        Early release{release.version ? ` ${release.version}` : ''}. CineLens is new and still being tested; expect rough
        edges, and keep copies of your projects.
      </div>
    </div>
  )
}

function Header() {
  return (
    <header className="header">
      <div className="wrap header-row">
        <a className="brand" href="#top">
          <Mark /> CineLens
        </a>
        <nav aria-label="Main">
          {links.map(([label, href]) => (
            <a key={href} href={href}>
              {label}
            </a>
          ))}
          <a className="nav-cta" href="#download">
            Download
          </a>
        </nav>
      </div>
    </header>
  )
}

function Hero() {
  return (
    <section className="hero" id="top">
      <div className="wrap">
        <p className="meta">Open-source video editor / Windows / GPL-3.0</p>
        <h1>A video editor that respects your pixels.</h1>
        <p className="lead">
          CineLens pairs a familiar Premiere-style timeline with an export pipeline built for fidelity: 32-bit float
          compositing, dithered 10-bit output, correct colour tags, and HDR10 and HLG. It does fewer things than the
          big editors, and tries to do each of them properly.
        </p>
        <div className="actions">
          <a className="btn primary" href="#download">
            Download for Windows
          </a>
          <a className="btn" href="#verification">
            How it is verified
          </a>
        </div>
      </div>
      <figure className="wrap figure wide">
        <a href={shots[0].src} target="_blank" rel="noopener">
          <img src={shots[0].src} alt={shots[0].alt} width="1924" height="1055" />
        </a>
        <figcaption>{shots[0].caption}</figcaption>
      </figure>
    </section>
  )
}

function Section({ id, number, title, intro, children }) {
  return (
    <section className="section" id={id}>
      <div className="wrap layout">
        <div className="side">
          <p className="num">{number}</p>
          <h2>{title}</h2>
        </div>
        <div className="main">
          {intro && <p className="intro">{intro}</p>}
          {children}
        </div>
      </div>
    </section>
  )
}

function Principles() {
  return (
    <Section
      id="about"
      number="01"
      title="What it is, and is not"
      intro="Most editors are compared on how many things they can do. CineLens is meant to be compared on what comes out of the export button, and how it feels to cut."
    >
      <div className="two">
        <div>
          <h3>It is</h3>
          <ul className="plain">
            <li>A multi-track editor with Premiere-style tools and shortcuts.</li>
            <li>An export pipeline measured against FFmpeg references.</li>
            <li>Free software you can read, build and change.</li>
            <li>Built one feature at a time, each with tests.</li>
          </ul>
        </div>
        <div>
          <h3>It is not, yet</h3>
          <ul className="plain">
            <li>Finished. This is an early 0.1 release.</li>
            <li>As broad as Resolve, Premiere or Kdenlive.</li>
            <li>Available outside Windows.</li>
            <li>A multi-camera, nested-sequence or collaboration tool.</li>
          </ul>
        </div>
      </div>
    </Section>
  )
}

function Features() {
  return (
    <Section id="features" number="02" title="Features" intro="What exists in the current build. Anything that touches picture or sound is covered by an automated test.">
      {features.map((g) => (
        <div className="group" key={g.group}>
          <h3 className="group-title">{g.group}</h3>
          <dl className="rows">
            {g.rows.map(([name, text]) => (
              <div className="row" key={name}>
                <dt>{name}</dt>
                <dd>{text}</dd>
              </div>
            ))}
          </dl>
        </div>
      ))}
    </Section>
  )
}

function Export() {
  return (
    <Section
      id="export"
      number="03"
      title="Export"
      intro="Fidelity is decided in a handful of places. These are the choices CineLens makes in each."
    >
      <ol className="steps">
        {pipeline.map(([name, text], i) => (
          <li key={name}>
            <span className="step-n">{i + 1}</span>
            <div>
              <h3>{name}</h3>
              <p>{text}</p>
            </div>
          </li>
        ))}
      </ol>

      <h3 className="table-title">Formats</h3>
      <div className="table-wrap">
        <table>
          <thead>
            <tr>
              <th scope="col">Format</th>
              <th scope="col">Pixel format</th>
              <th scope="col">Rate control</th>
              <th scope="col">Use</th>
            </tr>
          </thead>
          <tbody>
            {formats.map((r) => (
              <tr key={r[0]}>
                <th scope="row">{r[0]}</th>
                <td>{r[1]}</td>
                <td>{r[2]}</td>
                <td>{r[3]}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>
      <p className="note">
        H.264 and H.265 can be encoded on the CPU, which gives the smallest file for a given picture, or on an NVIDIA
        graphics card, which is faster and makes a larger file. The CPU encoder is the default.
      </p>

      <div className="figs">
        {shots.slice(1).map((s) => (
          <figure className="figure" key={s.id}>
            <a href={s.src} target="_blank" rel="noopener">
              <img src={s.src} alt={s.alt} loading="lazy" />
            </a>
            <figcaption>{s.caption}</figcaption>
          </figure>
        ))}
      </div>
    </Section>
  )
}

function Verification() {
  return (
    <Section
      id="verification"
      number="04"
      title="Verification"
      intro="A claim about picture or sound quality is only worth making if it can be measured. These are the checks that run, and what they found."
    >
      <div className="table-wrap">
        <table>
          <thead>
            <tr>
              <th scope="col">Check</th>
              <th scope="col">Result</th>
              <th scope="col">What it covers</th>
            </tr>
          </thead>
          <tbody>
            {checks.map(([a, b, c]) => (
              <tr key={a}>
                <th scope="row">{a}</th>
                <td className="mono">{b}</td>
                <td>{c}</td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>

      <h3 className="table-title">Measured results</h3>
      <dl className="rows">
        {measured.map(([name, text]) => (
          <div className="row" key={name}>
            <dt>{name}</dt>
            <dd>{text}</dd>
          </div>
        ))}
      </dl>
      <p className="note">
        CineLens has been measured against FFmpeg and against known-good test signals. It has not been compared frame by
        frame with Premiere Pro or DaVinci Resolve output, and this page does not claim it matches them.
      </p>
    </Section>
  )
}

function Roadmap() {
  const cols = [
    ['Built', status.done],
    ['In progress', status.now],
    ['Planned', status.next],
  ]
  return (
    <Section id="roadmap" number="05" title="Roadmap" intro="Where the project stands. Work is done one feature at a time, and shipped only when it has been measured.">
      <div className="three">
        {cols.map(([title, items]) => (
          <div key={title}>
            <h3>{title}</h3>
            <ul className="plain">
              {items.map((i) => (
                <li key={i}>{i}</li>
              ))}
            </ul>
          </div>
        ))}
      </div>
    </Section>
  )
}

function Download() {
  return (
    <Section id="download" number="06" title="Download">
      {release.files.length === 0 ? (
        <div className="callout">
          <p className="callout-head">There is no public build yet.</p>
          <p>The first release is being prepared. This page will carry the installer and its checksum.</p>
        </div>
      ) : (
        <>
          <p className="intro">
            CineLens {release.version} for Windows 10 and 11, 64-bit. Free, with no account or watermark.
          </p>
          <div className="table-wrap">
            <table className="downloads">
              <thead>
                <tr>
                  <th scope="col">File</th>
                  <th scope="col">Size</th>
                  <th scope="col">SHA-256</th>
                </tr>
              </thead>
              <tbody>
                {release.files
                  .slice()
                  .sort((a) => (a.kind === 'installer' ? -1 : 1))
                  .map((f) => (
                    <tr key={f.name}>
                      <th scope="row">
                        <a className={f.kind === 'installer' ? 'btn primary dl' : 'btn dl'} href={`./downloads/${f.name}`} download>
                          {f.kind === 'installer' ? 'Download installer' : 'Download portable zip'}
                        </a>
                        <span className="fname">{f.name}</span>
                      </th>
                      <td className="nowrap">{f.sizeMB} MB</td>
                      <td className="mono hash">{f.sha256}</td>
                    </tr>
                  ))}
              </tbody>
            </table>
          </div>
          <div className="callout warn">
            <p className="callout-head">Windows will say "unknown publisher".</p>
            <p>
              CineLens is not code-signed yet, so Windows SmartScreen shows <em>Windows protected your PC</em> the first
              time you run the installer. That is expected for an unsigned program, and it does not mean anything is
              wrong with the file. To continue, choose <strong>More info</strong>, then <strong>Run anyway</strong>.
              If you would rather check first, you can verify the file and read the source below.
            </p>
          </div>
          <h3 className="table-title">Check your download</h3>
          <p className="note flush">
            Open a Command Prompt in the folder with the file and run the line below. The result must match the SHA-256
            on this page exactly.
          </p>
          <pre className="code">certutil -hashfile {release.files.find((f) => f.kind === 'installer')?.name} SHA256</pre>
          <p className="note">
            {sourceUrl ? (
              <>
                Source code: <a href={sourceUrl}>{sourceUrl.replace(/^https?:\/\//, '')}</a>.{' '}
              </>
            ) : (
              <>Source code: available on request while the public repository is being set up. </>
            )}
            {scanUrl && (
              <>
                Virus scan: <a href={scanUrl}>VirusTotal report</a>.
              </>
            )}
          </p>
        </>
      )}
      <h3 className="table-title">Details</h3>
      <dl className="rows">
        <div className="row">
          <dt>System</dt>
          <dd>Windows 10 or 11, 64-bit.</dd>
        </div>
        <div className="row">
          <dt>Graphics</dt>
          <dd>Optional. An NVIDIA card enables fast H.264 and H.265 encoding; everything else runs on the CPU.</dd>
        </div>
        <div className="row">
          <dt>Licence</dt>
          <dd>GNU General Public License v3. Free to use, study, change and share.</dd>
        </div>
        <div className="row">
          <dt>Built with</dt>
          <dd>{builtWith.join(', ')}.</dd>
        </div>
      </dl>
    </Section>
  )
}

function Faq() {
  return (
    <Section id="faq" number="07" title="Questions">
      <div className="faq">
        {faq.map(([q, a]) => (
          <details key={q}>
            <summary>{q}</summary>
            <p>{a}</p>
          </details>
        ))}
      </div>
    </Section>
  )
}

function Footer() {
  return (
    <footer className="footer">
      <div className="wrap">
        <div className="footer-top">
          <span className="brand">
            <Mark /> CineLens
          </span>
          <span>
            A Dyumant Labs project, a division of Dyumant Technology and Solutions LLP. Free software under the GNU GPL
            v3.
          </span>
        </div>
        <p>
          Screenshots use footage from the Blender Foundation open movies{' '}
          <a href="https://durian.blender.org/">Sintel</a>, <a href="https://peach.blender.org/">Big Buck Bunny</a> and{' '}
          <a href="https://mango.blender.org/">Tears of Steel</a>, licensed CC BY 3.0. Premiere Pro, DaVinci Resolve,
          ProRes, DNxHR and other product names belong to their owners; CineLens is not affiliated with them.
        </p>
      </div>
    </footer>
  )
}

export default function App() {
  return (
    <>
      <a className="skip" href="#about">
        Skip to content
      </a>
      <Notice />
      <Header />
      <main>
        <Hero />
        <Principles />
        <Features />
        <Export />
        <Verification />
        <Roadmap />
        <Download />
        <Faq />
      </main>
      <Footer />
    </>
  )
}
