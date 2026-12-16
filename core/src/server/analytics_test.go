package server

import (
	"net/http/httptest"
	"strings"
	"testing"
)

func TestManagerAnalytics(t *testing.T) {
	const (
		zepto  = "deed5306-1bce-486b-b238-59cb84ebf7d1"
		ezepto = "412fc459-6a9b-411f-aa0b-22c39d907a4b"
		ecto   = "e58d5e1f-2ff6-4301-80d6-c3962d394805"
	)
	previousProduct, previousID := websiteProduct, serverID
	t.Cleanup(func() { websiteProduct, serverID = previousProduct, previousID })
	for _, tc := range []struct {
		product              Product
		host, path, id, page string
	}{
		{ProductZeptocore, "zeptocore.com", "/tool", zepto, "/tool"},
		{ProductZeptocore, "tool.zeptocore.com:443", "/my-project", zepto, "/workspace"},
		{ProductEzeptocore, "ezeptocore.com", "/", ezepto, "/tool"},
		{ProductEzeptocore, "WWW.EZEPTOCORE.COM.", "/my-project", ezepto, "/workspace"},
		{ProductEctocore, "ectocore.rocks", "/", ecto, "/tool"},
		{ProductEctocore, "www.ectocore.rocks", "/my-project", ecto, "/workspace"},
		{ProductZeptocore, "ectocore.rocks", "/my-project", ecto, "/workspace"},
		{ProductZeptocore, "localhost:8101", "/tool", "", ""},
		{ProductEzeptocore, "127.0.0.1:8100", "/my-project", "", ""},
		{ProductEctocore, "[::1]:8100", "/", "", ""},
		{ProductEctocore, "notectocore.rocks", "/my-project", "", ""},
		{ProductZeptocore, "zeptocore.com.example.org", "/tool", "", ""},
	} {
		t.Run(tc.host+tc.path, func(t *testing.T) {
			websiteProduct = tc.product
			req := httptest.NewRequest("GET", "https://"+tc.host+tc.path, nil)
			rec := httptest.NewRecorder()
			if err := handle(rec, req); err != nil {
				t.Fatal(err)
			}
			html := rec.Body.String()
			if rec.Code != 200 || html == "" {
				t.Fatalf("unexpected page response %d (%d bytes)", rec.Code, len(html))
			}
			if tc.id == "" {
				if strings.Contains(html, "umami.schollz.com") || strings.Contains(html, "managerBeforeSend") {
					t.Error("analytics enabled outside a hosted manager")
				}
				return
			}
			const script = `<script defer src="https://umami.schollz.com/script.js"`
			if strings.Count(html, "umami.schollz.com/script.js") != 1 ||
				!strings.Contains(html, script+` data-website-id="`+tc.id+`"`) ||
				!strings.Contains(html, `data-before-send="managerBeforeSend"`) {
				t.Fatalf("expected one tracker for %s", tc.id)
			}
			before, _, _ := strings.Cut(html, script)
			if !strings.Contains(before, "window.managerBeforeSend") || !strings.Contains(before, `url: "`+tc.page+`"`) {
				t.Errorf("missing privacy hook for %s before tracker", tc.page)
			}
		})
	}
}
