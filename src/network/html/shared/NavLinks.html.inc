<nav class="nav-links" aria-label="Pages">
  <a href="/">Home</a>
  <a href="/files">Files</a>
  <a href="/tbr">To Be Read</a>
  <a href="/fonts">Fonts</a>
  <a href="/sleep-themes">Sleep Themes</a>
  <a href="/bookfusion">BookFusion</a>
  <a href="/settings">Settings</a>
  <a href="/plugins">Plugins</a>
</nav>
<script>
  for (const a of document.querySelectorAll('.nav-links a')) {
    if (a.getAttribute('href') === location.pathname) a.setAttribute('aria-current', 'page');
  }
</script>
