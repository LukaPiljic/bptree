const REPO = 'https://github.com/LukaPiljic/bptree';
const PROFILE = 'https://github.com/LukaPiljic';

export function Footer() {
  return (
    <footer className="footer">
      <div className="footer-text">
        <p>The tree on this page is the project's C++ B+ tree, compiled to WebAssembly.</p>
        <p className="credit">
          Created by <a href={PROFILE}>Luka Piljic</a>
        </p>
      </div>
      <nav aria-label="Project links">
        <a href={REPO}>Source</a>
        <a href={`${REPO}/tree/main/docs`}>Docs</a>
        <a href="./third-party-notices.txt">Licenses</a>
        <a href={PROFILE}>Luka Piljic</a>
      </nav>
    </footer>
  );
}
