import { Injectable } from '@angular/core';
import shareRejectionExplanations from '../../assets/share-rejection-explanations.json';

@Injectable({
  providedIn: 'root'
})
export class ShareRejectionExplanationService {

  private readonly reasonMap: Map<string, string>;

  constructor() {
    const merged = Object.assign({}, ...shareRejectionExplanations);
    this.reasonMap = new Map(Object.entries(merged));
  }

  getExplanation(key: string): string | null {
    return this.reasonMap.get(key) ?? (this.getLabel(key) === 'Stale shares' ? this.reasonMap.get('stale') ?? null : null);
  }

  // Pool reasons remain unchanged in the API; normalize known display aliases only.
  getLabel(reason: string): string {
    const key = reason.trim().toLowerCase();
    if (['stale', 'stale share', 'stale shares', 'stale-share', 'sstale sshares'].includes(key)) {
      return 'Stale shares';
    }
    return reason;
  }
}
