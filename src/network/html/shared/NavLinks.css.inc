/* The tab bar on every page (shared/NavLinks.html.inc): one row on a computer,
   four even columns on a phone. */
.nav-links {
  display: flex;
  gap: 4px;
  margin: 0 0 20px;
  padding: 4px;
  background: var(--card-bg);
  border-radius: 8px;
  box-shadow: 0 2px 4px rgba(0, 0, 0, 0.1);
}
.nav-links a {
  flex: 1 1 auto;
  display: flex;
  align-items: center;
  justify-content: center;
  box-sizing: border-box;
  min-height: 40px;
  padding: 6px 8px;
  border-radius: 6px;
  color: var(--font-color);
  font-size: 15px;
  line-height: 1.2;
  text-align: center;
  text-decoration: none;
}
.nav-links a[aria-current] {
  background-color: var(--accent-color);
  color: white;
  font-weight: 600;
}
.nav-links a:not([aria-current]):hover {
  background-color: var(--accent-hover-color);
  color: white;
}
@media (max-width: 700px) {
  .nav-links { display: grid; grid-template-columns: repeat(4, 1fr); margin-bottom: 16px; }
  .nav-links a { min-height: 44px; padding: 4px 2px; font-size: 13px; }
}
@media (max-width: 600px) {
  body { padding: 10px; } /* the same on every page, so the bar doesn't move between them */
}
