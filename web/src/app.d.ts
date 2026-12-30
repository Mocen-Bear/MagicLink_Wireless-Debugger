declare global {
  namespace App {
    interface PageState {
      section?: { workspace: string; id: string };
    }
  }
}
export {};
