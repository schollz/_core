package server

import (
	"net/http/httptest"
	"strings"
	"testing"
)

func TestAutomaticDesktopInviteOnlyOnHostedWorkspaces(t *testing.T) {
	previousProduct, previousID := websiteProduct, serverID
	t.Cleanup(func() { websiteProduct, serverID = previousProduct, previousID })
	for _, tc := range []struct {
		product Product
		url     string
		invite  bool
	}{
		{ProductZeptocore, "zeptocore.com/tool", false},
		{ProductZeptocore, "tool.zeptocore.com/workspace", true},
		{ProductEzeptocore, "ezeptocore.com/", false},
		{ProductEzeptocore, "ezeptocore.com/workspace", true},
		{ProductEctocore, "ectocore.rocks/", false},
		{ProductEctocore, "ectocore.rocks/workspace", true},
		{ProductZeptocore, "localhost:8101/workspace", false},
		{ProductEzeptocore, "localhost:8100/test", false},
		{ProductEctocore, "ectocore.rocks.example.org/workspace", false},
	} {
		t.Run(tc.url, func(t *testing.T) {
			websiteProduct = tc.product
			response := httptest.NewRecorder()
			if err := handle(response, httptest.NewRequest("GET", "https://"+tc.url, nil)); err != nil {
				t.Fatal(err)
			}
			html := response.Body.String()
			if strings.Contains(html, `data-auto-invite="true"`) != tc.invite {
				t.Errorf("expected invitation = %t", tc.invite)
			}
			if tc.url == "localhost:8100/test" && !strings.Contains(html, `id="desktop-invite"`) {
				t.Error("missing manual preview on local workspace")
			}
			if strings.Count(html, `href="https://github.com/schollz/_core/releases/download/`) != 4 {
				t.Error("missing fallback links")
			}
		})
	}
}
